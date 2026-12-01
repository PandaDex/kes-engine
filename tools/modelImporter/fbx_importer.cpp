#include "fbx_importer.h"
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>
#include "gltf_importer.h"
#if defined(_WIN32)
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace
{
    static std::string GetEnvironmentVariable(const char* name)
    {
#if defined(_WIN32)
        char* value = nullptr;
        size_t valueLength = 0;
        if (_dupenv_s(&value, &valueLength, name) != 0 || value == nullptr)
            return {};

        std::string result(value, valueLength > 0 ? valueLength - 1 : 0);
        free(value);
        return result;
#else
        const char* value = std::getenv(name);
        return value ? std::string(value) : std::string();
#endif
    }

    static unsigned long CurrentProcessId()
    {
#if defined(_WIN32)
        return GetCurrentProcessId();
#else
        return static_cast<unsigned long>(getpid());
#endif
    }

    static std::string GetExecutableDirectory()
    {
#if defined(_WIN32)
        char modulePath[MAX_PATH] = {};
        const DWORD length = GetModuleFileNameA(nullptr, modulePath, MAX_PATH);
        if (length == 0 || length >= MAX_PATH)
            return {};

        return std::filesystem::path(std::string(modulePath, length)).parent_path().string();
#else
        std::error_code ec;
        const std::filesystem::path exe = std::filesystem::read_symlink("/proc/self/exe", ec);
        return ec ? std::string() : exe.parent_path().string();
#endif
    }

#if defined(_WIN32)
    static std::string GetWindowsErrorMessage(DWORD errorCode)
    {
        char* messageBuffer = nullptr;
        const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
        const DWORD length = FormatMessageA(flags, nullptr, errorCode, 0, (LPSTR)&messageBuffer, 0, nullptr);
        if (length == 0 || messageBuffer == nullptr)
            return "Windows error " + std::to_string(errorCode);

        std::string message(messageBuffer, length);
        LocalFree(messageBuffer);
        while (!message.empty() && (message.back() == '\r' || message.back() == '\n' || message.back() == ' '))
            message.pop_back();
        return message;
    }
#endif

    static std::string FindFBX2glTFExecutable()
    {
        namespace fs = std::filesystem;

        const std::string executableDirectory = GetExecutableDirectory();
        if (!executableDirectory.empty())
        {
            const std::vector<std::string> siblingCandidates = {
#if defined(_WIN32)
                "FBX2glTF-windows-x64.exe",
#endif
                "FBX2glTF"
            };

            for (const std::string& candidate : siblingCandidates)
            {
                const fs::path path = fs::path(executableDirectory) / candidate;
                if (fs::exists(path))
                    return path.lexically_normal().string();
            }
        }

        const std::string envPath = GetEnvironmentVariable("FBX2GLTF_PATH");
        if (!envPath.empty() && fs::exists(envPath))
            return envPath;

        const std::vector<std::string> relativeCandidates = {
            // Layout installed by external/download_external.(ps1|sh)
#if defined(_WIN32)
            "external/FBX2glTF/win64/FBX2glTF.exe",
#else
            "external/FBX2glTF/linux64/FBX2glTF",
#endif
            "FBX2glTF-windows-x64.exe",
            "FBX2glTF",
            "external/FBX2glTF/FBX2glTF-windows-x64.exe",
            "external/FBX2glTF/FBX2glTF",
            "external/FBX2glTF/bin/FBX2glTF-windows-x64.exe",
            "external/FBX2glTF/bin/FBX2glTF",
            "tools/FBX2glTF/FBX2glTF-windows-x64.exe",
            "tools/FBX2glTF/FBX2glTF"
        };

        fs::path current = fs::current_path();
        for (;;)
        {
            for (const std::string& candidate : relativeCandidates)
            {
                const fs::path path = current / candidate;
                if (fs::exists(path))
                    return path.lexically_normal().string();
            }

            const fs::path parent = current.parent_path();
            if (parent == current)
                break;
            current = parent;
        }

        return "FBX2glTF";
    }

    static std::string FailedExitMessage(const std::string& detail)
    {
        return "FBX2glTF failed with " + detail + ". Set FBX2GLTF_PATH to the converter executable if it is not on PATH.";
    }

#if defined(_WIN32)
    static std::string QuoteArgument(const std::string& value)
    {
        return "\"" + value + "\"";
    }

    static bool RunFBX2glTF(const std::string& executable, const std::string& inputPath, const std::string& outputPath, std::string& error)
    {
        const std::string command =
            QuoteArgument(executable) +
            " --binary --input " + QuoteArgument(inputPath) +
            " --output " + QuoteArgument(outputPath);

        STARTUPINFOA startupInfo = {};
        startupInfo.cb = sizeof(startupInfo);

        PROCESS_INFORMATION processInfo = {};
        std::vector<char> commandLine(command.begin(), command.end());
        commandLine.push_back('\0');

        // No application name: the bare "FBX2glTF" fallback has to search PATH.
        const BOOL created = CreateProcessA(
            nullptr,
            commandLine.data(),
            nullptr,
            nullptr,
            FALSE,
            0,
            nullptr,
            nullptr,
            &startupInfo,
            &processInfo
        );

        if (!created)
        {
            error = "Failed to launch FBX2glTF: " + GetWindowsErrorMessage(GetLastError());
            return false;
        }

        WaitForSingleObject(processInfo.hProcess, INFINITE);

        DWORD exitCode = 0;
        if (!GetExitCodeProcess(processInfo.hProcess, &exitCode))
        {
            const std::string launchError = GetWindowsErrorMessage(GetLastError());
            CloseHandle(processInfo.hThread);
            CloseHandle(processInfo.hProcess);
            error = "Failed to query FBX2glTF exit code: " + launchError;
            return false;
        }

        CloseHandle(processInfo.hThread);
        CloseHandle(processInfo.hProcess);

        if (exitCode != 0)
        {
            error = FailedExitMessage("exit code " + std::to_string(exitCode));
            return false;
        }

        return true;
    }
#else
    static bool RunFBX2glTF(const std::string& executable, const std::string& inputPath, const std::string& outputPath, std::string& error)
    {
        std::vector<std::string> args = { executable, "--binary", "--input", inputPath, "--output", outputPath };
        std::vector<char*> argv;
        for (std::string& arg : args)
            argv.push_back(arg.data());
        argv.push_back(nullptr);

        // posix_spawnp searches PATH for the bare "FBX2glTF" fallback.
        pid_t pid = 0;
        const int spawnError = posix_spawnp(&pid, executable.c_str(), nullptr, nullptr, argv.data(), environ);
        if (spawnError != 0)
        {
            error = "Failed to launch FBX2glTF: " + std::string(std::strerror(spawnError));
            return false;
        }

        int status = 0;
        while (waitpid(pid, &status, 0) < 0)
        {
            if (errno != EINTR)
            {
                error = "Failed to wait for FBX2glTF: " + std::string(std::strerror(errno));
                return false;
            }
        }

        if (WIFSIGNALED(status))
        {
            error = FailedExitMessage("signal " + std::to_string(WTERMSIG(status)));
            return false;
        }
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        {
            error = FailedExitMessage("exit code " + std::to_string(WEXITSTATUS(status)));
            return false;
        }

        return true;
    }
#endif
}

bool ImportFbxToKModel(const std::string& inputPath, const std::string& outputPath, std::string& error, const ModelImportOptions& options)
{
    namespace fs = std::filesystem;

    const std::string converter = FindFBX2glTFExecutable();
    std::error_code ec;
    const fs::path tempDirectory = fs::temp_directory_path(ec) / "kes-model-import";
    fs::create_directories(tempDirectory, ec);
    if (ec)
    {
        error = "Can't create a temp folder for the FBX conversion: " + ec.message();
        return false;
    }
    const fs::path tempOutputPath = tempDirectory /
        (fs::path(inputPath).stem().string() + "_" + std::to_string(CurrentProcessId()) + ".glb");

    if (!RunFBX2glTF(converter, inputPath, tempOutputPath.string(), error))
        return false;

    fs::path convertedGlbPath = tempOutputPath;
    if (!fs::exists(convertedGlbPath))
    {
        const fs::path fallbackPath = tempOutputPath.parent_path() / tempOutputPath.stem();
        if (fs::exists(fallbackPath))
            convertedGlbPath = fallbackPath;
    }

    if (!fs::exists(convertedGlbPath))
    {
        error = "FBX2glTF completed but did not produce the expected GLB output";
        return false;
    }

    ModelImportOptions convertedOptions = options;
    if (convertedOptions.originalSource.empty())
        convertedOptions.originalSource = inputPath;
    const bool imported = ImportGltfToKModel(convertedGlbPath.string(), outputPath, error, convertedOptions);
    fs::remove(convertedGlbPath, ec);
    return imported;
}
