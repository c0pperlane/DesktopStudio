#pragma once
#include <string>
#include <vector>
#include <map>
#include <stdexcept>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <sstream>
#include <iomanip>
#include <locale>

namespace json
{
struct Value
{
    enum Kind
    {
        Null,
        Boolean,
        Number,
        String,
        Array,
        Object
    } kind = Null;
    bool boolean = false;
    double number = 0;
    std::string string;
    std::vector<Value> array;
    std::map<std::string, Value> object;
    Value() = default;
    Value(const std::string &s) : kind(String), string(s) {}
    Value(const char *s) : Value(std::string(s)) {}
    Value(double n) : kind(Number), number(n) {}
    Value(int n) : Value(double(n)) {}
    Value(bool b) : kind(Boolean), boolean(b) {}
    Value &operator[](const std::string &key)
    {
        if (kind == Null)
            kind = Object;
        if (kind != Object)
            throw std::runtime_error("expected object");
        return object[key];
    }
    const Value &get(const std::string &key) const
    {
        static const Value missing;
        auto it = object.find(key);
        return it == object.end() ? missing : it->second;
    }
    std::string str(const std::string &fallback = {}) const
    {
        return kind == String ? string : fallback;
    }
    int integer(int fallback = 0) const
    {
        return kind == Number && number >= -2147483647 && number <= 2147483647 ? int(number) : fallback;
    }
    bool flag(bool fallback = false) const
    {
        return kind == Boolean ? boolean : fallback;
    }
};
inline void codepoint(std::string &dest, unsigned cp)
{
    if (cp < 128)
        dest.push_back(char(cp));
    else if (cp < 2048)
    {
        dest.push_back(char(0xc0 | (cp >> 6)));
        dest.push_back(char(0x80 | (cp & 63)));
    }
    else if (cp < 65536)
    {
        dest.push_back(char(0xe0 | (cp >> 12)));
        dest.push_back(char(0x80 | ((cp >> 6) & 63)));
        dest.push_back(char(0x80 | (cp & 63)));
    }
    else
    {
        dest.push_back(char(0xf0 | (cp >> 18)));
        dest.push_back(char(0x80 | ((cp >> 12) & 63)));
        dest.push_back(char(0x80 | ((cp >> 6) & 63)));
        dest.push_back(char(0x80 | (cp & 63)));
    }
}
struct Parser
{
    const std::string &s;
    size_t p = 0;
    [[noreturn]] void bad() const
    {
        throw std::runtime_error("invalid JSON at byte " + std::to_string(p));
    }
    void ws()
    {
        while (p < s.size() && (s[p] == ' ' || s[p] == '\n' || s[p] == '\r' || s[p] == '\t'))
            p++;
    }
    bool take(char c)
    {
        ws();
        if (p < s.size() && s[p] == c)
        {
            p++;
            return true;
        }
        return false;
    }
    unsigned hex()
    {
        unsigned x = 0;
        for (int i = 0; i < 4; i++)
        {
            if (p >= s.size())
                bad();
            char c = s[p++];
            int n = c >= '0' && c <= '9'   ? c - '0'
                    : c >= 'a' && c <= 'f' ? c - 'a' + 10
                    : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                           : -1;
            if (n < 0)
                bad();
            x = x * 16 + n;
        }
        return x;
    }
    std::string quoted()
    {
        if (!take('"'))
            bad();
        std::string out;
        while (p < s.size())
        {
            char c = s[p++];
            if (c == '"')
                return out;
            if ((unsigned char)c < 32)
                bad();
            if (c != '\\')
            {
                out += c;
                continue;
            }
            if (p == s.size())
                bad();
            c = s[p++];
            switch (c)
            {
            case '"':
            case '\\':
            case '/':
                out += c;
                break;
            case 'n':
                out += '\n';
                break;
            case 'r':
                out += '\r';
                break;
            case 't':
                out += '\t';
                break;
            case 'b':
                out += '\b';
                break;
            case 'f':
                out += '\f';
                break;
            case 'u': {
                unsigned n = hex();
                if (n >= 0xd800 && n <= 0xdbff)
                {
                    if (p + 2 > s.size() || s[p++] != '\\' || s[p++] != 'u')
                        bad();
                    unsigned low = hex();
                    if (low < 0xdc00 || low > 0xdfff)
                        bad();
                    n = 0x10000 + ((n - 0xd800) << 10) + (low - 0xdc00);
                }
                else if (n >= 0xdc00 && n <= 0xdfff)
                    bad();
                codepoint(out, n);
                break;
            }
            default:
                bad();
            }
        }
        bad();
    }
    Value parse(int depth = 0)
    {
        if (depth > 48)
            bad();
        ws();
        if (p >= s.size())
            bad();
        char c = s[p];
        if (c == '{')
        {
            ++p;
            Value v;
            v.kind = Value::Object;
            if (take('}'))
                return v;
            do
            {
                auto k = quoted();
                if (!take(':'))
                    bad();
                v[k] = parse(depth + 1);
            } while (take(','));
            if (!take('}'))
                bad();
            return v;
        }
        if (c == '[')
        {
            ++p;
            Value v;
            v.kind = Value::Array;
            if (take(']'))
                return v;
            do
            {
                v.array.push_back(parse(depth + 1));
            } while (take(','));
            if (!take(']'))
                bad();
            return v;
        }
        if (c == '"')
            return Value(quoted());
        for (auto pair : {std::pair<const char *, Value>{"true", Value(true)},
                          {"false", Value(false)},
                          {"null", Value()}})
        {
            std::string lit = pair.first;
            if (s.compare(p, lit.size(), lit) == 0)
            {
                p += lit.size();
                return pair.second;
            }
        }
        size_t start = p;
        if (c == '-')
            p++;
        if (p == s.size())
            bad();
        if (s[p] == '0')
            p++;
        else
        {
            if (s[p] < '1' || s[p] > '9')
                bad();
            while (p < s.size() && isdigit((unsigned char)s[p]))
                p++;
        }
        if (p < s.size() && s[p] == '.')
        {
            ++p;
            if (p == s.size() || !isdigit((unsigned char)s[p]))
                bad();
            while (p < s.size() && isdigit((unsigned char)s[p]))
                p++;
        }
        if (p < s.size() && (s[p] == 'e' || s[p] == 'E'))
        {
            ++p;
            if (p < s.size() && (s[p] == '-' || s[p] == '+'))
                p++;
            if (p == s.size() || !isdigit((unsigned char)s[p]))
                bad();
            while (p < s.size() && isdigit((unsigned char)s[p]))
                p++;
        }
        std::istringstream in(s.substr(start, p - start));
        in.imbue(std::locale::classic());
        double n;
        in >> n;
        if (!in || !std::isfinite(n))
            bad();
        return Value(n);
    }
};
inline Value parse(std::string s)
{
    if (s.size() >= 3 && s.compare(0, 3, "\xef\xbb\xbf") == 0)
        s.erase(0, 3);
    Parser r{s};
    auto v = r.parse();
    r.ws();
    if (r.p != s.size())
        r.bad();
    return v;
}
inline std::string dump(const Value &v)
{
    switch (v.kind)
    {
    case Value::Null:
        return "null";
    case Value::Boolean:
        return v.boolean ? "true" : "false";
    case Value::Number: {
        std::ostringstream o;
        o.imbue(std::locale::classic());
        o << std::setprecision(16) << v.number;
        return o.str();
    }
    case Value::String: {
        std::string out = "\"";
        char hex[7];
        for (unsigned char c : v.string)
        {
            if (c == '"' || c == '\\')
            {
                out += '\\';
                out += char(c);
            }
            else if (c < 32)
            {
                snprintf(hex, sizeof(hex), "\\u%04x", unsigned(c));
                out += hex;
            }
            else
                out += char(c);
        }
        return out + "\"";
    }
    case Value::Array: {
        std::string out = "[";
        for (const auto &i : v.array)
        {
            if (out.size() > 1)
                out += ",";
            out += dump(i);
        }
        return out + "]";
    }
    case Value::Object: {
        std::string out = "{";
        for (const auto &i : v.object)
        {
            if (out.size() > 1)
                out += ",";
            out += dump(Value(i.first)) + ":" + dump(i.second);
        }
        return out + "}";
    }
    }
    return "null";
}
} // namespace json