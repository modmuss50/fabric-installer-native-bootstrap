#pragma once

#include "Architecture.h"

#include <filesystem>

class Logger;

class JdkDownloader {
public:
	[[nodiscard]] static std::filesystem::path download(const std::filesystem::path& directory,
		Architecture::Value hostArch, Logger& logger);
};
