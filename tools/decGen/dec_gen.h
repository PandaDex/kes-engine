#pragma once
#include <map>
#include <string>
#include <vector>

namespace decgen
{
    struct Choice
    {
        std::string value;
        std::string label;
    };

    struct Key
    {
        std::string key;
        std::string type;
        std::string label;
        std::string defaultValue;
        std::string help;
        std::vector<Choice> choices;
        std::string member;
        std::string cppType;
        std::string minValue;
        std::string maxValue;
        std::vector<std::string> aliases;
        bool hidden = false;
    };

    struct Port
    {
        bool input = true;
        std::string name;
        std::string type = "void";
        std::string help;
        bool hidden = false;
    };

    enum class Kind
    {
        Point,
        Solid,
        Base,
        Component,
    };

    struct Class
    {
        Kind kind = Kind::Point;
        std::string name; // .dec class name
        std::string cppClass; // qualified with its namespaces and enclosing classes
        std::vector<std::string> cppBases;
        std::string description;
        std::string group;
        std::vector<std::string> bases; // .dec bases, explicit then from C++ inheritance
        std::string color;
        std::string size;
        std::vector<std::string> exclude;
        std::vector<std::string> components;
        std::vector<Choice> defaults;
        std::vector<Key> keys;
        std::vector<Port> ports;
        std::string file;
        int line = 0;
        bool reference = false; // scanned for inheritance only, not written
        bool standalone = false; // K_ENTITY with Components=, registered at runtime even when the list is empty
    };

    struct Enum
    {
        std::string name;
        std::vector<Choice> values;
        std::vector<std::string> enumerators;
    };

    struct ScanResult
    {
        std::vector<Class> classes;
        std::map<std::string, Enum> enums; // K_ENUM enums by unqualified name
        std::map<std::string, std::string> enumeratorValues; // "Enum::Enumerator" -> .dec value
        std::vector<std::string> errors; // "file:line: message"
    };

    // Adds the markup of one header. reference: classes only resolve inheritance.
    void ScanHeader(const std::string& text, const std::string& file, ScanResult& result, bool reference = false);
    // After every header: K_ENUM choices, C++ inheritance -> .dec bases, Exclude=, checks.
    void Resolve(ScanResult& result);

    struct WriteOptions
    {
        std::string fileName;
        std::string group;
        std::vector<std::string> includes;
        std::vector<std::string> notes;
        std::string regenerate;
    };
    std::string WriteDec(const ScanResult& result, const WriteOptions& options);

    struct CppOptions
    {
        std::string function;
        bool autoRegister = false;
    };
    std::string WriteCpp(const ScanResult& result, const CppOptions& options);
    bool HasRuntimeMarkup(const ScanResult& result);
}
