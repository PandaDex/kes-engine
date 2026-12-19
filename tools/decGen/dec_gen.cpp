#include "dec_gen.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <set>
#include <sstream>

namespace decgen
{
    namespace
    {
        enum class Tok
        {
            Ident,
            Number,
            String,
            Punct,
        };

        struct Token
        {
            Tok kind;
            std::string text; // strings: unescaped contents
            int line;
        };

        struct Lexed
        {
            std::vector<Token> tokens;
            std::map<int, std::string> lineComments; // // comments alone on their line
        };

        bool IsIdentStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
        bool IsIdentChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

        std::string Trim(const std::string& s)
        {
            size_t b = 0, e = s.size();
            while (b < e && std::isspace(static_cast<unsigned char>(s[b])))
                ++b;
            while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])))
                --e;
            return s.substr(b, e - b);
        }

        Lexed Lex(const std::string& src)
        {
            Lexed out;
            int line = 1;
            bool lineHasCode = false; // tokens before a // on this line make it a trailing comment
            size_t i = 0;
            const size_t n = src.size();
            auto newline = [&]
            {
                ++line;
                lineHasCode = false;
            };
            while (i < n)
            {
                const char c = src[i];
                if (c == '\n')
                {
                    newline();
                    ++i;
                    continue;
                }
                if (std::isspace(static_cast<unsigned char>(c)))
                {
                    ++i;
                    continue;
                }
                if (c == '/' && i + 1 < n && src[i + 1] == '/')
                {
                    size_t end = src.find('\n', i);
                    if (end == std::string::npos)
                        end = n;
                    if (!lineHasCode)
                        out.lineComments[line] = Trim(src.substr(i + 2, end - i - 2));
                    i = end;
                    continue;
                }
                if (c == '/' && i + 1 < n && src[i + 1] == '*')
                {
                    const size_t end = src.find("*/", i + 2);
                    const size_t stop = end == std::string::npos ? n : end + 2;
                    for (size_t k = i; k < stop; ++k)
                        if (src[k] == '\n')
                            ++line;
                    i = stop;
                    continue;
                }
                if (c == '#' && !lineHasCode)
                {
                    while (i < n && src[i] != '\n')
                    {
                        if (src[i] == '\\' && i + 1 < n && src[i + 1] == '\n')
                        {
                            ++line;
                            i += 2;
                            continue;
                        }
                        ++i;
                    }
                    continue;
                }
                lineHasCode = true;
                if (c == 'R' && i + 1 < n && src[i + 1] == '"')
                {
                    const size_t open = src.find('(', i + 2);
                    if (open != std::string::npos)
                    {
                        const std::string close = ")" + src.substr(i + 2, open - i - 2) + "\"";
                        const size_t end = src.find(close, open + 1);
                        const size_t stop = end == std::string::npos ? n : end + close.size();
                        std::string text = src.substr(open + 1, (end == std::string::npos ? n : end) - open - 1);
                        out.tokens.push_back({ Tok::String, text, line });
                        for (size_t k = i; k < stop; ++k)
                            if (src[k] == '\n')
                                ++line;
                        i = stop;
                        continue;
                    }
                }
                if (IsIdentStart(c))
                {
                    size_t j = i;
                    while (j < n && IsIdentChar(src[j]))
                        ++j;
                    out.tokens.push_back({ Tok::Ident, src.substr(i, j - i), line });
                    i = j;
                    continue;
                }
                if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(src[i + 1]))))
                {
                    size_t j = i;
                    while (j < n && (IsIdentChar(src[j]) || src[j] == '.' ||
                                        ((src[j] == '-' || src[j] == '+') && (src[j - 1] == 'e' || src[j - 1] == 'E'))))
                        ++j;
                    out.tokens.push_back({ Tok::Number, src.substr(i, j - i), line });
                    i = j;
                    continue;
                }
                if (c == '"' || c == '\'')
                {
                    const char quote = c;
                    std::string text;
                    size_t j = i + 1;
                    while (j < n && src[j] != quote)
                    {
                        if (src[j] == '\\' && j + 1 < n)
                        {
                            const char e = src[j + 1];
                            text += e == 'n' ? '\n' : e == 't' ? '\t' : e;
                            j += 2;
                            continue;
                        }
                        if (src[j] == '\n')
                            ++line;
                        text += src[j++];
                    }
                    out.tokens.push_back({ quote == '"' ? Tok::String : Tok::Number, text, line });
                    i = j + 1;
                    continue;
                }
                if (c == ':' && i + 1 < n && src[i + 1] == ':')
                {
                    out.tokens.push_back({ Tok::Punct, "::", line });
                    i += 2;
                    continue;
                }
                out.tokens.push_back({ Tok::Punct, std::string(1, c), line });
                ++i;
            }
            return out;
        }

        struct Arg
        {
            std::string name; // empty: positional
            std::string value;
            std::vector<Choice> list;
            bool isList = false;
        };

        struct Macro
        {
            std::string name;
            std::vector<Arg> args;
            int line = 0;
            std::string comment;

            const Arg* Named(const char* key) const
            {
                for (const Arg& a : args)
                    if (a.name == key)
                        return &a;
                return nullptr;
            }
            std::string Get(const char* key, const std::string& fallback = {}) const
            {
                const Arg* a = Named(key);
                return a ? a->value : fallback;
            }
            std::vector<std::string> Positional() const
            {
                std::vector<std::string> out;
                for (const Arg& a : args)
                    if (a.name.empty())
                        out.push_back(a.value);
                return out;
            }
        };

        std::string JoinTokens(const std::vector<Token>& tokens, size_t begin, size_t end)
        {
            std::string out;
            bool strings = false;
            for (size_t i = begin; i < end; ++i)
            {
                const Token& t = tokens[i];
                if (t.kind == Tok::String)
                {
                    out += t.text; // adjacent literals concatenate
                    strings = true;
                    continue;
                }
                if (!out.empty() && !strings && (t.kind == Tok::Ident || t.kind == Tok::Number) &&
                    (tokens[i - 1].kind == Tok::Ident || tokens[i - 1].kind == Tok::Number))
                    out += ' ';
                out += t.text;
            }
            return out;
        }

        Arg ParseArg(const std::vector<Token>& t, size_t begin, size_t end)
        {
            Arg arg;
            if (end - begin >= 2 && t[begin].kind == Tok::Ident && t[begin + 1].text == "=")
            {
                arg.name = t[begin].text;
                begin += 2;
            }
            if (begin < end && t[begin].text == "{")
            {
                arg.isList = true;
                size_t i = begin + 1;
                while (i < end && t[i].text != "}")
                {
                    if (t[i].text == ",")
                    {
                        ++i;
                        continue;
                    }
                    Choice c;
                    c.value = t[i].text;
                    ++i;
                    if (i < end && t[i].text == ":")
                    {
                        c.label = i + 1 < end ? t[i + 1].text : std::string();
                        i += 2;
                    }
                    else
                    {
                        c.label = c.value;
                    }
                    arg.list.push_back(c);
                }
                return arg;
            }
            arg.value = JoinTokens(t, begin, end);
            return arg;
        }

        // t[open] is '('; returns the index after the matching ')'.
        size_t ParseMacroArgs(const std::vector<Token>& t, size_t open, std::vector<Arg>& out)
        {
            int depth = 0;
            size_t argBegin = open + 1;
            for (size_t i = open; i < t.size(); ++i)
            {
                const std::string& s = t[i].kind == Tok::Punct ? t[i].text : std::string();
                if (s == "(" || s == "{")
                    ++depth;
                else if (s == ")" || s == "}")
                {
                    --depth;
                    if (depth == 0)
                    {
                        if (i > argBegin)
                            out.push_back(ParseArg(t, argBegin, i));
                        return i + 1;
                    }
                }
                else if (s == "," && depth == 1)
                {
                    out.push_back(ParseArg(t, argBegin, i));
                    argBegin = i + 1;
                }
            }
            return t.size();
        }

        std::string FormatNumber(const std::string& text)
        {
            std::string s = text;
            while (!s.empty() && (s.back() == 'f' || s.back() == 'F' || s.back() == 'u' || s.back() == 'U' || s.back() == 'l' || s.back() == 'L'))
                s.pop_back();
            char* end = nullptr;
            const double v = std::strtod(s.c_str(), &end);
            if (s.empty() || (end && *end))
                return text;
            char buffer[64];
            std::snprintf(buffer, sizeof(buffer), "%g", v);
            return buffer;
        }

        bool IsNumberText(const std::string& s)
        {
            if (s.empty())
                return false;
            char* end = nullptr;
            std::string t = s;
            while (!t.empty() && (t.back() == 'f' || t.back() == 'F'))
                t.pop_back();
            std::strtod(t.c_str(), &end);
            return end && !*end;
        }

        // Numbers of an initializer like { 1.0f, -2, 3 } as "1 -2 3".
        std::string NumberList(const std::vector<Token>& t, size_t begin, size_t end)
        {
            std::string out;
            bool negative = false;
            for (size_t i = begin; i < end; ++i)
            {
                if (t[i].text == "-")
                {
                    negative = true;
                    continue;
                }
                if (t[i].kind != Tok::Number)
                    continue;
                if (!out.empty())
                    out += ' ';
                out += FormatNumber((negative ? "-" : "") + t[i].text);
                negative = false;
            }
            return out;
        }

        std::string KeyFromMember(std::string name)
        {
            if (name.rfind("m_", 0) == 0)
                name = name.substr(2);
            while (!name.empty() && name.back() == '_')
                name.pop_back();
            if (!name.empty())
                name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
            return name;
        }

        std::string TypeFromCpp(const std::vector<std::string>& typeTokens)
        {
            std::string last;
            std::string joined;
            for (const std::string& s : typeTokens)
            {
                if (s == "const" || s == "static" || s == "mutable" || s == "inline" || s == "constexpr" || s == "volatile")
                    continue;
                joined += s;
                if (s != "::")
                    last = s;
            }
            static const std::set<std::string> ints = { "int", "unsigned", "short", "long", "size_t", "int8_t", "uint8_t",
                "int16_t", "uint16_t", "int32_t", "uint32_t", "int64_t", "uint64_t" };
            if (last == "float" || last == "double")
                return "float";
            if (ints.count(last))
                return "integer";
            if (last == "bool")
                return "boolean";
            if (joined == "std::string" || last == "string")
                return "string";
            if (last == "Vector3")
                return "vector";
            return "enum:" + last;
        }

        std::string Location(const std::string& file, int line)
        {
            return file + ":" + std::to_string(line) + ": ";
        }

        struct Scope
        {
            int depth; // brace depth inside the class body
            std::vector<size_t> classes; // ScanResult::classes of this C++ class
            std::string cppName;
        };

        // A // comment block directly above `line` (separator lines like "// ----" end it).
        std::string CommentAbove(const Lexed& lexed, int line)
        {
            std::vector<std::string> parts;
            for (int l = line - 1;; --l)
            {
                auto it = lexed.lineComments.find(l);
                if (it == lexed.lineComments.end())
                    break;
                const std::string& text = it->second;
                if (text.empty() || text.find("---") != std::string::npos || text.find("===") != std::string::npos)
                    break;
                parts.push_back(text);
            }
            std::reverse(parts.begin(), parts.end());
            std::string out;
            for (const std::string& p : parts)
                out += (out.empty() ? "" : " ") + p;
            return out;
        }

        Macro ReadMacro(const Lexed& lexed, size_t& i)
        {
            const std::vector<Token>& t = lexed.tokens;
            Macro m;
            m.name = t[i].text;
            m.line = t[i].line;
            m.comment = CommentAbove(lexed, m.line);
            i = ParseMacroArgs(t, i + 1, m.args);
            return m;
        }

        bool IsMarkup(const std::string& s)
        {
            return s == "K_ENTITY" || s == "K_BASE" || s == "K_PROPERTY" || s == "K_KEY" || s == "K_INPUT" ||
                s == "K_OUTPUT" || s == "K_ENUM" || s == "K_VALUE" || s == "K_STRUCT" || s == "K_COMPONENT";
        }

        std::vector<std::string> SplitList(const std::string& s)
        {
            std::vector<std::string> out;
            std::stringstream in(s);
            std::string item;
            while (std::getline(in, item, ','))
                if (!Trim(item).empty())
                    out.push_back(Trim(item));
            return out;
        }

        Class ClassFromMacro(const Macro& m, const std::string& file, bool reference, const std::string& fallbackName,
            const std::function<void(int, const std::string&)>& error)
        {
            Class c;
            c.file = file;
            c.line = m.line;
            c.reference = reference;
            const std::vector<std::string> pos = m.Positional();
            if (m.name == "K_BASE")
                c.kind = Kind::Base;
            else if (!pos.empty() && pos[0] == "Solid")
                c.kind = Kind::Solid;
            else if (!pos.empty() && pos[0] != "Point")
                error(m.line, "K_ENTITY kind must be Point or Solid, not " + pos[0]);
            c.name = m.Get("Name", fallbackName);
            c.description = m.Get("Description", m.comment);
            c.group = m.Get("Group");
            c.color = m.Get("Color");
            c.size = m.Get("Size");
            c.bases = SplitList(m.Get("Bases"));
            c.exclude = SplitList(m.Get("Exclude"));
            c.components = SplitList(m.Get("Components"));
            if (const Arg* defaults = m.Named("Defaults"))
                c.defaults = defaults->list;
            return c;
        }

        Key KeyFromMacro(const Macro& m)
        {
            Key k;
            k.key = m.Get("Key");
            k.type = m.Get("Type");
            k.label = m.Get("Label");
            k.defaultValue = m.Get("Default");
            k.help = m.Get("Help", m.comment);
            if (const Arg* c = m.Named("Choices"))
                k.choices = c->list;
            k.minValue = m.Get("Min");
            k.maxValue = m.Get("Max");
            k.aliases = SplitList(m.Get("Aliases"));
            k.hidden = m.Get("Hidden") == "1";
            return k;
        }
    }

    void ScanHeader(const std::string& text, const std::string& file, ScanResult& result, bool reference)
    {
        const Lexed lexed = Lex(text);
        const std::vector<Token>& t = lexed.tokens;
        std::vector<Scope> scopes;
        std::vector<std::pair<int, std::string>> namespaces; // body depth, name ("" when anonymous)
        std::vector<Macro> pendingClass;
        bool pendingEnum = false;
        Macro pendingProperty;
        bool haveProperty = false;
        int depth = 0;
        auto error = [&](int line, const std::string& message) { result.errors.push_back(Location(file, line) + message); };
        auto currentClasses = [&]() -> const std::vector<size_t>*
        {
            if (scopes.empty() || scopes.back().depth != depth)
                return nullptr;
            return &scopes.back().classes;
        };
        // The generated registration is a global function, so it names types with every enclosing scope.
        auto qualify = [&](const std::string& name)
        {
            std::string prefix;
            if (!scopes.empty())
                prefix = scopes.back().cppName;
            else
            {
                for (const auto& entry : namespaces)
                {
                    if (!entry.second.empty())
                        prefix += (prefix.empty() ? "" : "::") + entry.second;
                }
            }
            return prefix.empty() || name.empty() ? name : prefix + "::" + name;
        };

        size_t i = 0;
        while (i < t.size())
        {
            const Token& tok = t[i];
            if (tok.kind == Tok::Ident && IsMarkup(tok.text) && i + 1 < t.size() && t[i + 1].text == "(")
            {
                Macro m = ReadMacro(lexed, i);
                if (m.name == "K_ENTITY" && m.Named("Components"))
                {
                    Class c = ClassFromMacro(m, file, reference, std::string(), error);
                    c.standalone = true;
                    if (c.name.empty())
                        error(m.line, "K_ENTITY with Components= needs a Name=");
                    else
                        result.classes.push_back(c);
                }
                else if (m.name == "K_ENTITY" || m.name == "K_BASE")
                    pendingClass.push_back(m);
                else if (m.name == "K_COMPONENT")
                {
                    const std::vector<std::string> pos = m.Positional();
                    if (scopes.empty() || scopes.back().depth != depth || !scopes.back().classes.empty())
                        error(m.line, "K_COMPONENT must be the first markup in a struct body");
                    else if (pos.empty())
                        error(m.line, "K_COMPONENT needs a name");
                    else
                    {
                        Class c;
                        c.kind = Kind::Component;
                        c.name = pos[0];
                        c.cppClass = scopes.back().cppName;
                        c.description = m.comment;
                        c.file = file;
                        c.line = m.line;
                        c.reference = reference;
                        scopes.back().classes.push_back(result.classes.size());
                        result.classes.push_back(c);
                    }
                }
                else if (m.name == "K_ENUM")
                    pendingEnum = true;
                else if (m.name == "K_PROPERTY")
                {
                    pendingProperty = m;
                    haveProperty = true;
                }
                else if (m.name == "K_KEY" || m.name == "K_INPUT" || m.name == "K_OUTPUT")
                {
                    const std::vector<size_t>* classes = currentClasses();
                    if (!classes || classes->empty())
                    {
                        error(m.line, m.name + " outside a K_ENTITY / K_BASE / K_COMPONENT body");
                        continue;
                    }
                    const std::vector<std::string> pos = m.Positional();
                    if (m.name == "K_KEY")
                    {
                        Key k = KeyFromMacro(m);
                        if (k.key.empty() && !pos.empty())
                            k.key = pos[0];
                        if (k.type.empty() && pos.size() > 1)
                            k.type = pos[1];
                        if (k.key.empty() || k.type.empty())
                        {
                            error(m.line, "K_KEY needs a key and a type");
                            continue;
                        }
                        for (size_t c : *classes)
                            result.classes[c].keys.push_back(k);
                    }
                    else
                    {
                        Port p;
                        p.input = m.name == "K_INPUT";
                        p.name = m.Get("Name", pos.empty() ? std::string() : pos[0]);
                        p.type = m.Get("Type", pos.size() > 1 ? pos[1] : std::string("void"));
                        p.help = m.Get("Help", m.comment);
                        p.hidden = m.Get("Hidden") == "1";
                        if (p.name.empty())
                        {
                            error(m.line, m.name + " needs a name");
                            continue;
                        }
                        for (size_t c : *classes)
                            result.classes[c].ports.push_back(p);
                    }
                }
                continue; // K_VALUE outside an enum and K_STRUCT are ignored
            }

            if (tok.kind == Tok::Ident && tok.text == "namespace")
            {
                // namespace [A::B] { ... }; aliases and using-directives end at ';' or '='
                size_t j = i + 1;
                std::string name;
                while (j < t.size() && t[j].text != "{" && t[j].text != ";" && t[j].text != "=")
                {
                    if (t[j].kind == Tok::Ident || t[j].text == "::")
                        name += t[j].text;
                    ++j;
                }
                if (j < t.size() && t[j].text == "{")
                {
                    namespaces.emplace_back(depth + 1, name);
                    ++depth;
                    i = j + 1;
                }
                else
                    i = j;
                continue;
            }

            if (tok.kind == Tok::Ident && tok.text == "enum")
            {
                // enum [class|struct] Name [: type] { A, K_VALUE(...) B = 2, ... };
                size_t j = i + 1;
                if (j < t.size() && (t[j].text == "class" || t[j].text == "struct"))
                    ++j;
                std::string name = j < t.size() && t[j].kind == Tok::Ident ? t[j].text : std::string();
                while (j < t.size() && t[j].text != "{" && t[j].text != ";")
                    ++j;
                if (j >= t.size() || t[j].text == ";")
                {
                    i = j + 1;
                    continue;
                }
                Enum e;
                e.name = name;
                Macro valueMacro;
                bool haveValue = false;
                size_t k = j + 1;
                while (k < t.size() && t[k].text != "}")
                {
                    if (t[k].kind == Tok::Ident && t[k].text == "K_VALUE" && k + 1 < t.size() && t[k + 1].text == "(")
                    {
                        valueMacro = ReadMacro(lexed, k);
                        haveValue = true;
                        continue;
                    }
                    if (t[k].kind == Tok::Ident)
                    {
                        Choice c;
                        c.value = haveValue ? valueMacro.Get("Value", t[k].text) : t[k].text;
                        c.label = haveValue ? valueMacro.Get("Label", t[k].text) : t[k].text;
                        e.values.push_back(c);
                        e.enumerators.push_back(t[k].text);
                        haveValue = false;
                        result.enumeratorValues[name + "::" + t[k].text] = c.value;
                        while (k < t.size() && t[k].text != "," && t[k].text != "}")
                            ++k;
                        if (k < t.size() && t[k].text == ",")
                            ++k;
                        continue;
                    }
                    ++k;
                }
                if (pendingEnum && !name.empty())
                    result.enums[name] = e;
                pendingEnum = false;
                i = k + 1;
                continue;
            }

            if (tok.kind == Tok::Ident && (tok.text == "class" || tok.text == "struct") &&
                !(i > 0 && t[i - 1].text == "enum"))
            {
                size_t j = i + 1;
                // Skip attributes and export macros: the name is the last ident before ':' / '{'
                std::string name;
                while (j < t.size() && t[j].text != ":" && t[j].text != "{" && t[j].text != ";" && t[j].text != "(" && t[j].text != ">")
                {
                    if (t[j].kind == Tok::Ident && t[j].text != "final")
                        name = t[j].text;
                    ++j;
                }
                if (j >= t.size() || t[j].text == ";" || t[j].text == "(" || t[j].text == ">")
                {
                    // forward declaration, elaborated type or template parameter
                    i = j;
                    continue;
                }
                std::vector<std::string> bases;
                if (t[j].text == ":")
                {
                    std::string last;
                    int angle = 0;
                    for (++j; j < t.size() && t[j].text != "{"; ++j)
                    {
                        if (t[j].text == "<")
                            ++angle;
                        else if (t[j].text == ">")
                            --angle;
                        else if (angle == 0 && t[j].text == ",")
                        {
                            if (!last.empty())
                                bases.push_back(last);
                            last.clear();
                        }
                        else if (angle == 0 && t[j].kind == Tok::Ident && t[j].text != "public" && t[j].text != "protected" &&
                                 t[j].text != "private" && t[j].text != "virtual")
                            last = t[j].text;
                    }
                    if (!last.empty())
                        bases.push_back(last);
                }
                if (j >= t.size())
                    break;
                Scope scope;
                scope.depth = depth + 1;
                scope.cppName = qualify(name);
                for (const Macro& m : pendingClass)
                {
                    Class c = ClassFromMacro(m, file, reference, name, error);
                    c.cppClass = scope.cppName;
                    c.cppBases = bases;
                    if (!c.components.empty())
                        error(m.line, "Components= is for a K_ENTITY that stands alone, not one on a class");
                    scope.classes.push_back(result.classes.size());
                    result.classes.push_back(c);
                }
                pendingClass.clear();
                scopes.push_back(scope);
                ++depth;
                i = j + 1;
                continue;
            }

            if (tok.text == "{" && tok.kind == Tok::Punct)
            {
                ++depth;
                ++i;
                continue;
            }
            if (tok.text == "}" && tok.kind == Tok::Punct)
            {
                if (!scopes.empty() && scopes.back().depth == depth)
                {
                    if (haveProperty)
                        error(pendingProperty.line, "K_PROPERTY not followed by a member");
                    haveProperty = false;
                    scopes.pop_back();
                }
                if (!namespaces.empty() && namespaces.back().first == depth)
                    namespaces.pop_back();
                --depth;
                ++i;
                continue;
            }

            if (tok.kind == Tok::Ident && (tok.text == "public" || tok.text == "protected" || tok.text == "private") &&
                i + 1 < t.size() && t[i + 1].text == ":")
            {
                i += 2;
                continue;
            }

            if (haveProperty && currentClasses())
            {
                // The member after K_PROPERTY: tokens up to ';' at this level.
                const Macro m = pendingProperty;
                haveProperty = false;
                size_t end = i;
                int nest = 0;
                for (; end < t.size(); ++end)
                {
                    const std::string& s = t[end].text;
                    if (t[end].kind != Tok::Punct)
                        continue;
                    if (s == "(" || s == "{" || s == "[")
                        ++nest;
                    else if (s == ")" || s == "}" || s == "]")
                        --nest;
                    else if (s == ";" && nest == 0)
                        break;
                }
                size_t init = end;
                for (size_t k = i; k < end; ++k)
                {
                    if (t[k].kind == Tok::Punct && (t[k].text == "=" || t[k].text == "{"))
                    {
                        init = k;
                        break;
                    }
                }
                // Declarator: the type, then the member name (the last identifier before the initializer).
                size_t nameIndex = init;
                for (size_t k = i; k < init; ++k)
                    if (t[k].kind == Tok::Ident)
                        nameIndex = k;
                const std::string member = nameIndex < init ? t[nameIndex].text : std::string();
                std::vector<std::string> typeTokens;
                for (size_t k = i; k < nameIndex; ++k)
                    typeTokens.push_back(t[k].text);

                Key k = KeyFromMacro(m);
                if (k.key.empty())
                    k.key = KeyFromMember(member);
                const std::string cppType = TypeFromCpp(typeTokens);
                k.member = member;
                k.cppType = cppType;
                if (k.type.empty())
                    k.type = cppType;
                if (k.defaultValue.empty() && init < end)
                {
                    const size_t vb = t[init].text == "=" ? init + 1 : init;
                    if (cppType == "boolean")
                    {
                        for (size_t q = vb; q < end; ++q)
                            if (t[q].text == "true" || t[q].text == "false")
                                k.defaultValue = t[q].text == "true" ? "1" : "0";
                    }
                    else if (cppType == "vector" || cppType == "float" || cppType == "integer")
                        k.defaultValue = NumberList(t, vb, end);
                    else if (cppType == "string")
                    {
                        for (size_t q = vb; q < end; ++q)
                            if (t[q].kind == Tok::String)
                                k.defaultValue += t[q].text;
                    }
                    else if (cppType.rfind("enum:", 0) == 0)
                    {
                        for (size_t q = vb; q < end; ++q)
                            if (t[q].kind == Tok::Ident)
                                k.defaultValue = "enumval:" + t[q].text;
                    }
                }
                if (member.empty())
                    error(m.line, "K_PROPERTY not followed by a member");
                else
                    for (size_t c : *currentClasses())
                        result.classes[c].keys.push_back(k);
                i = end + 1;
                continue;
            }
            ++i;
        }
        if (!pendingClass.empty())
            error(pendingClass.back().line, pendingClass.back().name + " not followed by a class");
    }

    void Resolve(ScanResult& result)
    {
        // K_ENUM types -> choices; enum defaults -> the enumerator's value.
        for (Class& c : result.classes)
        {
            for (Key& k : c.keys)
            {
                if (k.type.rfind("enum:", 0) != 0)
                {
                    if (k.defaultValue.rfind("enumval:", 0) == 0)
                        k.defaultValue.clear();
                    continue;
                }
                const std::string enumName = k.type.substr(5);
                auto it = result.enums.find(enumName);
                if (it == result.enums.end() || it->second.values.empty())
                {
                    result.errors.push_back(Location(c.file, c.line) + c.name + "." + k.key + ": type " + enumName +
                        " isn't float/int/bool/std::string/Vector3 or a K_ENUM enum; give Type=");
                    k.type = "string";
                    continue;
                }
                k.type = "choices";
                if (k.choices.empty())
                    k.choices = it->second.values;
                if (k.defaultValue.rfind("enumval:", 0) == 0)
                {
                    const std::string enumerator = k.defaultValue.substr(8);
                    auto value = result.enumeratorValues.find(enumName + "::" + enumerator);
                    k.defaultValue = value != result.enumeratorValues.end() ? value->second : enumerator;
                }
            }
        }

        for (const Class& c : result.classes)
        {
            if (c.kind != Kind::Component || c.reference)
                continue;
            for (const Key& k : c.keys)
            {
                if (k.member.empty())
                    continue;
                if (k.cppType.rfind("enum:", 0) == 0)
                {
                    auto it = result.enums.find(k.cppType.substr(5));
                    if (it == result.enums.end() || it->second.values.empty())
                        result.errors.push_back(Location(c.file, c.line) + c.name + "." + k.key + ": component members must be "
                            "float/int/bool/std::string/Vector3 or a K_ENUM enum");
                }
                if ((!k.minValue.empty() || !k.maxValue.empty()) && k.cppType != "float" && k.cppType != "integer")
                    result.errors.push_back(Location(c.file, c.line) + c.name + "." + k.key + ": Min/Max are for numbers");
            }
        }

        // Component classes list keys and ports inline, like a hand-written .dec.
        for (Class& c : result.classes)
        {
            if (!c.standalone)
                continue;
            for (const std::string& name : c.components)
            {
                const Class* component = nullptr;
                for (const Class& other : result.classes)
                {
                    if (other.kind == Kind::Component && other.name == name)
                        component = &other;
                }
                if (!component)
                {
                    result.errors.push_back(Location(c.file, c.line) + c.name + ": no K_COMPONENT(" + name + ")");
                    continue;
                }
                c.keys.insert(c.keys.end(), component->keys.begin(), component->keys.end());
                // Inputs with the same name go to every component that has one: list it once.
                for (const Port& port : component->ports)
                {
                    if (std::none_of(c.ports.begin(), c.ports.end(), [&](const Port& p) { return p.input == port.input && p.name == port.name; }))
                        c.ports.push_back(port);
                }
            }
            for (const Choice& value : c.defaults)
            {
                auto key = std::find_if(c.keys.begin(), c.keys.end(), [&](const Key& k) { return k.key == value.value; });
                if (key == c.keys.end())
                    result.errors.push_back(Location(c.file, c.line) + c.name + ": Defaults names " + value.value + ", which none of its components has");
                else
                    key->defaultValue = value.label;
            }
        }

        // C++ class with several .dec names is inherited under its own name.
        for (Class& c : result.classes)
        {
            for (const std::string& cppBase : c.cppBases)
            {
                const Class* base = nullptr;
                for (const Class& b : result.classes)
                {
                    // Bases are written as in the source; compare the unqualified names.
                    const size_t scope = b.cppClass.rfind("::");
                    if (b.cppClass.compare(scope == std::string::npos ? 0 : scope + 2, std::string::npos, cppBase) != 0 || &b == &c)
                        continue;
                    if (!base || b.name == cppBase)
                        base = &b;
                }
                if (base && std::find(c.bases.begin(), c.bases.end(), base->name) == c.bases.end())
                    c.bases.push_back(base->name);
            }
        }

        for (Class& c : result.classes)
        {
            if (c.exclude.empty())
                continue;
            auto excluded = [&](const std::string& name)
            { return std::find(c.exclude.begin(), c.exclude.end(), name) != c.exclude.end(); };
            c.keys.erase(std::remove_if(c.keys.begin(), c.keys.end(), [&](const Key& k) { return excluded(k.key); }), c.keys.end());
            c.ports.erase(std::remove_if(c.ports.begin(), c.ports.end(), [&](const Port& p) { return excluded(p.name); }), c.ports.end());
        }

        std::map<std::string, const Class*> names;
        for (const Class& c : result.classes)
        {
            if (c.reference)
                continue;
            const bool component = c.kind == Kind::Component;
            auto [it, inserted] = names.emplace((component ? "component " : "class ") + c.name, &c);
            if (!inserted)
                result.errors.push_back(Location(c.file, c.line) + it->first + " is also defined at " + it->second->file +
                    ":" + std::to_string(it->second->line));
            std::set<std::string> keys;
            for (const Key& k : c.keys)
            {
                if (!keys.insert(k.key).second)
                    result.errors.push_back(Location(c.file, c.line) + c.name + ": key " + k.key + " declared twice");
                for (const std::string& alias : k.aliases)
                {
                    if (!keys.insert(alias).second)
                        result.errors.push_back(Location(c.file, c.line) + c.name + ": key " + alias + " declared twice");
                }
            }
        }
    }

    namespace
    {
        std::string Quote(const std::string& s)
        {
            std::string out = "\"";
            for (char ch : s)
            {
                if (ch == '"')
                    out += "'"; // the .dec format has no escapes
                else if (ch != '\n' && ch != '\r')
                    out += ch;
            }
            return out + "\"";
        }

        bool NumericType(const std::string& type)
        {
            return type == "float" || type == "integer" || type == "boolean";
        }

        void WriteClass(std::ostringstream& o, const Class& c, const std::string& fileGroup)
        {
            o << (c.kind == Kind::Base ? "@BaseClass" : c.kind == Kind::Solid ? "@SolidClass" : "@PointClass");
            if (!c.bases.empty())
            {
                o << " base(";
                for (size_t i = 0; i < c.bases.size(); ++i)
                    o << (i ? ", " : "") << c.bases[i];
                o << ")";
            }
            if (!c.group.empty() && c.group != fileGroup)
                o << " group(" << Quote(c.group) << ")";
            if (!c.color.empty())
                o << " color(" << c.color << ")";
            if (!c.size.empty() && c.kind == Kind::Point)
                o << " size(" << c.size << ")";
            if (c.kind == Kind::Base)
                o << " = " << c.name;
            else
                o << "\n\t= " << c.name;
            if (!c.description.empty())
                o << " : " << Quote(c.description);
            o << "\n[\n";
            for (const Key& k : c.keys)
            {
                if (k.hidden)
                    continue;
                o << "\t" << k.key << "(" << k.type << ") : " << Quote(k.label.empty() ? k.key : k.label);
                // Empty default before help: "" for number/vector/choice keys, omitted for text keys.
                if (!k.defaultValue.empty() || !k.help.empty() || k.type == "choices")
                {
                    o << " :";
                    if (NumericType(k.type) && IsNumberText(k.defaultValue))
                        o << " " << FormatNumber(k.defaultValue);
                    else if (!k.defaultValue.empty() || NumericType(k.type) || k.type == "choices" || k.type == "vector")
                        o << " " << Quote(k.defaultValue);
                }
                if (!k.help.empty())
                    o << " : " << Quote(k.help);
                if (!k.choices.empty())
                {
                    o << " =\n\t[\n";
                    for (const Choice& ch : k.choices)
                        o << "\t\t" << Quote(ch.value) << " : " << Quote(ch.label) << "\n";
                    o << "\t]";
                }
                o << "\n";
            }
            const bool anyKey = std::any_of(c.keys.begin(), c.keys.end(), [](const Key& k) { return !k.hidden; });
            const bool anyPort = std::any_of(c.ports.begin(), c.ports.end(), [](const Port& p) { return !p.hidden; });
            if (anyKey && anyPort)
                o << "\n";
            for (const Port& p : c.ports)
            {
                if (p.hidden)
                    continue;
                o << "\t" << (p.input ? "input " : "output ") << p.name << "(" << p.type << ")";
                if (!p.help.empty())
                    o << " : " << Quote(p.help);
                o << "\n";
            }
            o << "]\n";
        }
    }

    std::string WriteDec(const ScanResult& result, const WriteOptions& options)
    {
        std::ostringstream o;
        o << "//=============================================================================\n";
        o << "// " << options.fileName << " - generated by dec-gen. Don't edit: change the K_ENTITY /\n";
        o << "// K_PROPERTY / K_KEY markup in the entity headers (engine/reflection.h)";
        if (!options.regenerate.empty())
            o << "\n// and " << options.regenerate;
        o << ".\n";
        for (const std::string& note : options.notes)
            o << "//" << (note.empty() ? "" : "   " + note) << "\n";
        o << "//=============================================================================\n";
        for (const std::string& include : options.includes)
            o << "@include " << Quote(include) << "\n";
        if (!options.group.empty())
            o << "\n@Group " << Quote(options.group) << "\n";

        const char* sections[] = { "base classes", "point entities", "solid entities" };
        const Kind kinds[] = { Kind::Base, Kind::Point, Kind::Solid };
        for (int s = 0; s < 3; ++s)
        {
            bool first = true;
            for (const Class& c : result.classes)
            {
                if (c.reference || c.kind != kinds[s])
                    continue;
                if (first)
                    o << "\n// ---------------------------------------------------------------- " << sections[s] << "\n";
                first = false;
                o << "\n";
                WriteClass(o, c, options.group);
            }
        }
        return o.str();
    }

    namespace
    {
        std::string CppString(const std::string& s)
        {
            std::string out = "\"";
            for (char ch : s)
            {
                if (ch == '"' || ch == '\\')
                    out += '\\';
                if (ch == '\n')
                    out += "\\n";
                else if (ch != '\r')
                    out += ch;
            }
            return out + "\"";
        }

        std::string CppNumber(const std::string& s, const char* fallback)
        {
            return IsNumberText(s) ? "double(" + s + ")" : std::string(fallback);
        }

        std::string KeySetter(const Class& c, const Key& k, const ScanResult& result)
        {
            const std::string self = "static_cast<" + c.cppClass + "*>(p)";
            std::string body;
            if (k.member.empty())
                body = "return " + self + "->ApplyKey(" + CppString(k.key) + ", v);";
            else if (k.cppType == "float" || k.cppType == "integer")
            {
                body = std::string("return entitykeys::") + (k.cppType == "float" ? "ApplyFloat" : "ApplyInt") + "(" + self + "->" +
                    k.member + ", v, " + CppNumber(k.minValue, "entitykeys::kNoMin") + ", " + CppNumber(k.maxValue, "entitykeys::kNoMax") + ");";
            }
            else if (k.cppType == "boolean")
                body = "return entitykeys::ApplyBool(" + self + "->" + k.member + ", v);";
            else if (k.cppType == "string")
                body = "return entitykeys::ApplyString(" + self + "->" + k.member + ", v);";
            else if (k.cppType == "vector")
                body = "return entitykeys::ApplyVector(" + self + "->" + k.member + ", v);";
            else
            {
                const Enum& e = result.enums.at(k.cppType.substr(5));
                const std::string type = "std::remove_cvref_t<decltype(" + c.cppClass + "::" + k.member + ")>";
                body = "using E = " + type + "; return entitykeys::ApplyEnum<E>(" + self + "->" + k.member + ", v, { ";
                for (size_t i = 0; i < e.values.size(); ++i)
                    body += std::string(i ? ", " : "") + "{ " + CppString(e.values[i].value) + ", E::" + e.enumerators[i] + " }";
                body += " });";
            }
            return "[](void* p, const std::string& v) { " + body + " }";
        }

        void WriteComponent(std::ostringstream& o, const Class& c, const ScanResult& result)
        {
            o << "    {\n";
            o << "        ComponentType& type = registry.AddComponent<" << c.cppClass << ">();\n";
            o << "        type.keys = {\n";
            for (const Key& k : c.keys)
            {
                const std::string setter = KeySetter(c, k, result);
                o << "            { " << CppString(k.key) << ", " << setter << " },\n";
                for (const std::string& alias : k.aliases)
                    o << "            { " << CppString(alias) << ", " << setter << " },\n";
            }
            o << "        };\n";
            o << "        type.inputs = {\n";
            for (const Port& port : c.ports)
            {
                if (port.input)
                    o << "            { " << CppString(port.name) << ", " << CppString(port.type) << ", [](void* p, const EntityInput& in) { static_cast<"
                      << c.cppClass << "*>(p)->Input" << port.name << "(in); } },\n";
            }
            o << "        };\n";
            o << "        type.outputs = {\n";
            for (const Port& port : c.ports)
            {
                if (!port.input)
                    o << "            { " << CppString(port.name) << ", " << CppString(port.type) << " },\n";
            }
            o << "        };\n";
            o << "    }\n";
        }
    }

    bool HasRuntimeMarkup(const ScanResult& result)
    {
        return std::any_of(result.classes.begin(), result.classes.end(),
            [](const Class& c) { return !c.reference && (c.kind == Kind::Component || c.standalone); });
    }

    std::string WriteCpp(const ScanResult& result, const CppOptions& options)
    {
        std::ostringstream o;
        o << "// Generated by dec-gen from the K_COMPONENT / K_ENTITY markup. Don't edit.\n";
        o << "#include <string>\n";
        o << "#include <type_traits>\n";
        o << "#include \"ecs_reflection.h\"\n";
        std::set<std::string> included;
        for (const Class& c : result.classes)
        {
            if (!c.reference && c.kind == Kind::Component && included.insert(c.file).second)
                o << "#include " << CppString(c.file) << "\n";
        }
        o << "\nvoid " << options.function << "(EntityClassRegistry& registry)\n{\n";
        if (!HasRuntimeMarkup(result))
            o << "    (void)registry;\n";
        for (const Class& c : result.classes)
        {
            if (!c.reference && c.kind == Kind::Component)
                WriteComponent(o, c, result);
        }
        for (const Class& c : result.classes)
        {
            if (c.reference || !c.standalone)
                continue;
            o << "    registry.AddClass({ " << CppString(c.name) << ", " << (c.kind == Kind::Solid ? "true" : "false") << ", { ";
            for (size_t i = 0; i < c.components.size(); ++i)
                o << (i ? ", " : "") << CppString(c.components[i]);
            o << " }, { ";
            for (size_t i = 0; i < c.defaults.size(); ++i)
                o << (i ? ", " : "") << "{ " << CppString(c.defaults[i].value) << ", " << CppString(c.defaults[i].label) << " }";
            o << " } });\n";
        }
        o << "}\n";
        if (options.autoRegister)
        {
            o << "\nnamespace\n{\n";
            o << "    [[maybe_unused]] const bool registered = (AddEntityTypeRegistration(&" << options.function << "), true);\n";
            o << "}\n";
        }
        return o.str();
    }
}
