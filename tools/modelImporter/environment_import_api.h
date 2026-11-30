#pragma once
#include <string>
#include "environment_bake.h"

bool CanImportEnvironmentSource(const std::string& path);
bool ImportEnvironmentToKEnv(const std::string& inputPath, const std::string& outputPath, std::string& error,
    const EnvironmentBakeOptions& options = {});
