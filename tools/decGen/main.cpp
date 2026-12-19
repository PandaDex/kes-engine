#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>
#include "dec_gen.h"

namespace fs = std::filesystem;

namespace
{
    void PrintUsage()
    {
        std::cout << "Usage: dec-gen [--out <file.dec>] [--cpp <file.cpp>] [options] <header or folder>...\n"
                     "  --group <name>       @Group of the file (classes without Group= go there)\n"
                     "  --include <file>     @include line, e.g. base.dec (repeatable)\n"
                     "  --ref <folder>       scan for C++ base classes only, e.g. the engine for a game (repeatable)\n"
                     "  --note <text>        extra header comment line (repeatable)\n"
                     "  --regenerate <text>  how to regenerate, written in the header comment\n"
                     "  --cpp <file>         C++ registering the K_COMPONENT types and component classes\n"
                     "  --cpp-function <fn>  name of the function it defines (default RegisterEntityTypesGenerated)\n"
                     "  --auto-register      have the engine call that function (games)\n"
                     "Writes files only when they change. Without any entity markup the .dec is not written; the\n"
                     ".cpp always is.\n";
    }

    std::vector<fs::path> Headers(const fs::path& input)
    {
        std::vector<fs::path> out;
        if (fs::is_regular_file(input))
            out.push_back(input);
        else if (fs::is_directory(input))
        {
            for (const fs::directory_entry& e : fs::recursive_directory_iterator(input))
            {
                const std::string ext = e.path().extension().string();
                if (e.is_regular_file() && (ext == ".h" || ext == ".hpp"))
                    out.push_back(e.path());
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    int WriteIfChanged(const std::string& path, const std::string& text)
    {
        std::string existing;
        {
            std::ifstream file(path, std::ios::binary);
            existing.assign((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        }
        if (existing == text)
            return 1;
        if (fs::path(path).has_parent_path())
            fs::create_directories(fs::path(path).parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << text;
        file.close();
        if (file.fail())
        {
            std::cerr << "dec-gen: can't write " << path << "\n";
            return -1;
        }
        return 0;
    }

    bool Scan(const fs::path& input, decgen::ScanResult& result, bool reference)
    {
        if (!fs::exists(input))
        {
            std::cerr << "dec-gen: " << input.string() << " doesn't exist\n";
            return false;
        }
        for (const fs::path& header : Headers(input))
        {
            std::ifstream file(header, std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            decgen::ScanHeader(text, header.generic_string(), result, reference);
        }
        return true;
    }
}

int main(int argc, char* argv[])
{
    std::string out;
    std::string cppOut;
    decgen::WriteOptions options;
    decgen::CppOptions cppOptions;
    cppOptions.function = "RegisterEntityTypesGenerated";
    std::vector<std::string> inputs;
    std::vector<std::string> refs;
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        auto value = [&]() -> std::string
        {
            if (i + 1 >= argc)
            {
                std::cerr << "dec-gen: " << arg << " needs a value\n";
                std::exit(1);
            }
            return argv[++i];
        };
        if (arg == "--out")
            out = value();
        else if (arg == "--group")
            options.group = value();
        else if (arg == "--include")
            options.includes.push_back(value());
        else if (arg == "--ref")
            refs.push_back(value());
        else if (arg == "--note")
            options.notes.push_back(value());
        else if (arg == "--regenerate")
            options.regenerate = value();
        else if (arg == "--cpp")
            cppOut = value();
        else if (arg == "--cpp-function")
            cppOptions.function = value();
        else if (arg == "--auto-register")
            cppOptions.autoRegister = true;
        else if (arg == "--help" || arg == "-h")
        {
            PrintUsage();
            return 0;
        }
        else
            inputs.push_back(arg);
    }
    if ((out.empty() && cppOut.empty()) || inputs.empty())
    {
        PrintUsage();
        return 1;
    }

    decgen::ScanResult result;
    bool ok = true;
    for (const std::string& ref : refs)
        ok = Scan(ref, result, true) && ok;
    for (const std::string& input : inputs)
        ok = Scan(input, result, false) && ok;
    decgen::Resolve(result);
    for (const std::string& error : result.errors)
        std::cerr << error << "\n";
    if (!ok || !result.errors.empty())
        return 1;

    if (!cppOut.empty())
    {
        const int written = WriteIfChanged(cppOut, decgen::WriteCpp(result, cppOptions));
        if (written < 0)
            return 1;
        if (written == 0)
            std::cout << "dec-gen: wrote " << cppOut << "\n";
    }
    if (out.empty())
        return 0;

    const size_t count = std::count_if(result.classes.begin(), result.classes.end(),
        [](const decgen::Class& c) { return !c.reference && c.kind != decgen::Kind::Component; });
    if (count == 0)
    {
        std::cout << "dec-gen: no K_ENTITY / K_BASE markup, " << out << " not written\n";
        return 0;
    }

    options.fileName = fs::path(out).filename().string();
    const int written = WriteIfChanged(out, decgen::WriteDec(result, options));
    if (written < 0)
        return 1;
    if (written == 0)
        std::cout << "dec-gen: wrote " << out << " (" << count << " classes)\n";
    else
        std::cout << "dec-gen: " << out << " is up to date (" << count << " classes)\n";
    return 0;
}
