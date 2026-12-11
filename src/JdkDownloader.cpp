#include "JdkDownloader.h"
#include "HttpClient.h"
#include "JdkDownloads.h"
#include "Logger.h"
#include "ProxyDiscovery.h"
#include "Sha256.h"
#include "resource.h"

#include <atomic>
#include <cstdint>
#include <exception>
#include <expected>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <Windows.h>
#include <Commctrl.h>
#include <objbase.h>

namespace {
	constexpr std::wstring_view dialogTitle{L"Fabric Installer"};
	constexpr std::wstring_view dialogHeading{L"Downloading Java"};
	constexpr std::wstring_view dialogContent{L"Downloading the Java runtime for Fabric Installer."};

	std::filesystem::path temporaryPath(const std::filesystem::path& directory) {
		GUID id{};
		wchar_t name[39]{};

		if (FAILED(::CoCreateGuid(&id)) || !::StringFromGUID2(id, name, static_cast<int>(std::size(name)))) {
			throw std::runtime_error("Could not name the temporary JDK download");
		}

		return directory / (std::wstring{name} + L".part");
	}

	struct PartialArchive {
		std::filesystem::path path;

		~PartialArchive() {
			std::error_code ignored;
			std::filesystem::remove(path, ignored);
		}
	};

	struct Progress {
		std::atomic<std::optional<int>> percent{std::nullopt};
		std::atomic<bool> finished{};
		bool marquee{true};
	};

	struct DownloadCancelled : std::exception {};

	std::expected<std::uint64_t, std::exception_ptr> downloadFromHost(const std::wstring& url, std::string_view sha256,
		const std::filesystem::path& partial,
		Logger& logger, Progress& progress, std::stop_token stop) {
		logger.log(std::format(L"Downloading JDK from {}", url));
		const HttpClient client;
		std::exception_ptr failure;

		for (const auto& proxy : ProxyDiscovery::candidates(url)) {
			if (stop.stop_requested()) {
				throw DownloadCancelled{};
			}

			if (proxy) {
				logger.log(std::format(L"Trying JDK download through proxy {} (port {})", proxy->address, proxy->port));
			} else {
				logger.log(L"Trying JDK download with a direct connection");
			}

			progress.percent = std::nullopt;

			Sha256 hash{};
			std::uint64_t written{};

			try {
				auto response{client.request({.url = url, .stop = stop, .proxy = proxy})};
				const auto length{response.contentLength};

				if (length) {
					progress.percent = *length == 0 ? 100 : 0;
				}

				std::ofstream file;
				file.exceptions(std::ios::failbit | std::ios::badbit);
				file.open(partial, std::ios::binary);

				for (const auto bytes : response.data) {
					file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
					hash.update(bytes);
					written += bytes.size();

					if (length) {
						progress.percent = written >= *length ? 100 :
							static_cast<int>(100.0 * static_cast<double>(written) / static_cast<double>(*length));
					}
				}

				file.close();
			} catch (const std::ios_base::failure&) {
				throw;
			} catch (const Sha256::Error&) {
				throw;
			} catch (const std::runtime_error& error) {
				if (stop.stop_requested()) {
					throw DownloadCancelled{};
				}

				logger.log(std::format("JDK download attempt failed: {}", error.what()).c_str());
				failure = std::current_exception();
				continue;
			}

			const auto digestHex{hash.finishHex()};

			if (digestHex != sha256) {
				logger.log(std::format("JDK SHA-256 mismatch: expected {}, got {}", sha256, digestHex).c_str());
				return std::unexpected{std::make_exception_ptr(std::runtime_error("JDK download SHA-256 checksum mismatch"))};
			}

			return written;
		}

		return std::unexpected{failure};
	}

	void downloadArchive(const JdkDownloads::Download& download, const std::filesystem::path& destination,
		Logger& logger, Progress& progress, std::stop_token stop) {
		std::filesystem::create_directories(destination.parent_path());
		const PartialArchive partial{temporaryPath(destination.parent_path())};
		std::exception_ptr failure;

		for (const auto host : download.hosts) {
			const auto url{std::format(L"https://{}{}", host, download.path)};
			const auto written{downloadFromHost(url, download.sha256, partial.path, logger, progress, stop)};

			if (written) {
				std::filesystem::rename(partial.path, destination);
				logger.log(std::format(L"Saved JDK archive to {} ({} bytes, SHA-256 verified)", destination.native(), *written));
				return;
			}

			failure = written.error();
		}

		if (failure) {
			std::rethrow_exception(failure);
		}

		throw std::runtime_error("No JDK download hosts configured");
	}

	HRESULT CALLBACK updateDialog(HWND dialog, UINT notification, WPARAM, LPARAM, LONG_PTR context) noexcept {
		auto& progress{*reinterpret_cast<Progress*>(context)};

		if (notification == TDN_CREATED) {
			const auto style{::GetWindowLongPtrW(dialog, GWL_EXSTYLE)};
			::SetWindowLongPtrW(dialog, GWL_EXSTYLE, (style & ~(WS_EX_DLGMODALFRAME | WS_EX_TOOLWINDOW)) | WS_EX_APPWINDOW);

			const auto icon{::LoadIconW(::GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_ICON1))};
			if (icon) {
				::SendMessageW(dialog, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
				::SendMessageW(dialog, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
			}

			::SetWindowPos(dialog, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
			::SendMessageW(dialog, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 0);
		}

		if (notification == TDN_TIMER) {
			if (progress.finished) {
				::SendMessageW(dialog, TDM_CLICK_BUTTON, IDCANCEL, 0);
				return S_OK;
			}

			const auto percent{progress.percent.load()};
			const bool marquee{!percent.has_value()};

			if (marquee != progress.marquee) {
				::SendMessageW(dialog, TDM_SET_MARQUEE_PROGRESS_BAR, marquee, 0);
				::SendMessageW(dialog, TDM_SET_PROGRESS_BAR_MARQUEE, marquee, 0);
				progress.marquee = marquee;
			}

			if (percent) {
				::SendMessageW(dialog, TDM_SET_PROGRESS_BAR_POS, static_cast<WPARAM>(*percent), 0);
			}
		}

		return S_OK;
	}
}

std::filesystem::path JdkDownloader::download(const std::filesystem::path& directory,
	Architecture::Value hostArch, Logger& logger) {
	const auto& download{hostArch == Architecture::ARM64 ? JdkDownloads::arm64 : JdkDownloads::x64};
	const auto destination{directory / download.fileName};
	Progress progress;
	std::exception_ptr failure;

	const TASKDIALOGCONFIG config{
		.cbSize = sizeof(TASKDIALOGCONFIG),
		.hInstance = ::GetModuleHandleW(nullptr),
		.dwFlags = TDF_SHOW_MARQUEE_PROGRESS_BAR | TDF_CALLBACK_TIMER,
		.dwCommonButtons = TDCBF_CANCEL_BUTTON,
		.pszWindowTitle = dialogTitle.data(),
		.pszMainIcon = MAKEINTRESOURCEW(IDI_ICON1),
		.pszMainInstruction = dialogHeading.data(),
		.pszContent = dialogContent.data(),
		.pfCallback = updateDialog,
		.lpCallbackData = reinterpret_cast<LONG_PTR>(&progress),
	};

	HRESULT result{};
	{
		std::jthread worker{[&](std::stop_token stop) {
			try {
				downloadArchive(download, destination, logger, progress, stop);
			} catch (...) {
				failure = std::current_exception();
			}

			progress.finished = true;
		}};

		result = ::TaskDialogIndirect(&config, nullptr, nullptr, nullptr);
	}

	if (FAILED(result)) {
		throw std::runtime_error("Could not show the JDK download progress dialog");
	}

	if (failure) {
		try {
			std::rethrow_exception(failure);
		} catch (const DownloadCancelled&) {
			logger.log(L"JDK download cancelled");
			return {};
		}
	}

	return destination;
}
