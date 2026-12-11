#pragma once

#include <array>
#include <span>
#include <string_view>

namespace JdkDownloads {
	struct Download {
		std::wstring_view path;
		std::span<const std::wstring_view> hosts;
		std::wstring_view fileName;
		std::string_view sha256;
	};

	inline constexpr std::array<std::wstring_view, 3> mavenHosts{
		L"maven.fabricmc.net",
		L"maven2.fabricmc.net",
		L"maven3.fabricmc.net",
	};

	// Replace the placeholder Maven paths and fill in the checksums after publishing.
	inline constexpr Download x64{
		.path = L"/net/fabricmc/fabric-installer-runtime/placeholder/fabric-installer-runtime-placeholder-windows-x64.zip",
		.hosts = mavenHosts,
		.fileName = L"fabric-installer-runtime-windows-x64.zip",
		.sha256 = {},
	};

	inline constexpr Download arm64{
		.path = L"/net/fabricmc/fabric-installer-runtime/placeholder/fabric-installer-runtime-placeholder-windows-arm64.zip",
		.hosts = mavenHosts,
		.fileName = L"fabric-installer-runtime-windows-arm64.zip",
		.sha256 = {},
	};
}
