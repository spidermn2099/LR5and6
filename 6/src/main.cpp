// RegExport: export of a training registry branch to JSON and import back.
// Lab 6, section A, variant 4. Windows API, C++14, Visual Studio 2022.
// Only branches under HKCU\Software\LabRegExport are ever touched.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "Advapi32.lib")
#endif

namespace {

const wchar_t kLabRoot[] = L"Software\\LabRegExport";
const char kResultsDir[] = "results";
const uint64_t kSeed = 4;          // variant number: data is reproducible
const size_t kValuesPerKey = 5;    // values in one leaf key
const size_t kKeysPerSection = 4;  // leaf keys in one section
const int kMaxDepth = 64;

// ---------------------------------------------------------------- model
struct Value {
    std::wstring name;
    DWORD type = 0;
    std::vector<BYTE> data;
};

struct Key {
    std::wstring name;
    std::vector<Value> values;
    std::vector<Key> subkeys;
};

struct Counts {
    size_t keys = 0;
    size_t values = 0;
};

void CountTree(const Key& key, Counts& counts) {
    ++counts.keys;
    counts.values += key.values.size();
    for (const Key& sub : key.subkeys) CountTree(sub, counts);
}

// --------------------------------------------------------------- errors
std::string ErrorText(LONG code) {
    char buffer[256] = {};
    const DWORD length = FormatMessageA(
        FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
        static_cast<DWORD>(code),
        MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), buffer,
        static_cast<DWORD>(sizeof(buffer)), nullptr);
    std::string text(buffer, length);
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n' ||
                             text.back() == ' ')) {
        text.pop_back();
    }
    return length ? text : std::string("no description");
}

bool Fail(const char* api, const std::string& operation, LONG code) {
    std::fprintf(stderr, "ERROR: %s failed (%s): code %ld, %s\n", api,
                 operation.c_str(), static_cast<long>(code),
                 ErrorText(code).c_str());
    return false;
}

bool FailText(const std::string& message) {
    std::fprintf(stderr, "ERROR: %s\n", message.c_str());
    return false;
}

// ----------------------------------------------------------- UTF-8 / hex
std::string ToUtf8(const std::wstring& text) {
    if (text.empty()) return std::string();
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(),
        static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) throw std::runtime_error("WideCharToMultiByte failed");
    std::string result(static_cast<size_t>(size), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, text.c_str(),
            static_cast<int>(text.size()), &result[0], size, nullptr,
            nullptr) != size) {
        throw std::runtime_error("WideCharToMultiByte failed");
    }
    return result;
}

std::wstring FromUtf8(const std::string& text) {
    if (text.empty()) return std::wstring();
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) throw std::runtime_error("invalid UTF-8 text");
    std::wstring result(static_cast<size_t>(size), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(),
            static_cast<int>(text.size()), &result[0], size) != size) {
        throw std::runtime_error("invalid UTF-8 text");
    }
    return result;
}

void AppendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

std::string HexEncode(const std::vector<BYTE>& data) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(data.size() * 2);
    for (BYTE b : data) {
        out += digits[b >> 4];
        out += digits[b & 0x0F];
    }
    return out;
}

int HexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::vector<BYTE> HexDecode(const std::string& text) {
    if (text.size() % 2 != 0) throw std::runtime_error("odd hex length");
    std::vector<BYTE> out;
    for (size_t i = 0; i < text.size(); i += 2) {
        const int hi = HexDigit(text[i]);
        const int lo = HexDigit(text[i + 1]);
        if (hi < 0 || lo < 0) throw std::runtime_error("bad hex digit");
        out.push_back(static_cast<BYTE>(hi * 16 + lo));
    }
    return out;
}

bool ParseU64(const std::string& text, uint64_t& out) {
    if (text.empty()) return false;
    out = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        const uint64_t digit = static_cast<uint64_t>(c - '0');
        if (out > (~0ull - digit) / 10) return false;  // overflow
        out = out * 10 + digit;
    }
    return true;
}

// REG_SZ data are stored with a terminating zero character.
std::vector<BYTE> BytesFromString(const std::wstring& text) {
    std::vector<BYTE> bytes((text.size() + 1) * sizeof(wchar_t), 0);
    if (!text.empty()) {
        std::memcpy(bytes.data(), text.data(), text.size() * sizeof(wchar_t));
    }
    return bytes;
}

std::wstring StringFromBytes(const std::vector<BYTE>& bytes) {
    std::wstring text(bytes.size() / sizeof(wchar_t), L'\0');
    if (!text.empty()) {
        std::memcpy(&text[0], bytes.data(), text.size() * sizeof(wchar_t));
    }
    while (!text.empty() && text.back() == L'\0') text.pop_back();
    return text;
}

template <typename T>
std::vector<BYTE> BytesFromNumber(T number) {
    std::vector<BYTE> bytes(sizeof(T));
    std::memcpy(bytes.data(), &number, sizeof(T));
    return bytes;
}

const char* TypeName(DWORD type) {
    switch (type) {
        case REG_SZ: return "REG_SZ";
        case REG_DWORD: return "REG_DWORD";
        case REG_QWORD: return "REG_QWORD";
        case REG_BINARY: return "REG_BINARY";
        default: return nullptr;
    }
}

bool SizeMatchesType(DWORD type, size_t size) {
    if (type == REG_DWORD) return size == 4;
    if (type == REG_QWORD) return size == 8;
    return true;
}

// ---------------------------------------------------------- branch paths
bool ValidBranch(const std::string& branch) {
    if (branch.empty() || branch.size() > 100) return false;
    if (branch.front() == '\\' || branch.back() == '\\') return false;
    for (size_t i = 0; i < branch.size(); ++i) {
        const char c = branch[i];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-' ||
                        c == '\\';
        if (!ok) return false;
        if (c == '\\' && branch[i - 1] == '\\') return false;
    }
    return true;
}

std::wstring BranchPath(const std::string& branch) {
    return std::wstring(kLabRoot) + L"\\" +
           std::wstring(branch.begin(), branch.end());
}

// ------------------------------------------------- reading the registry
// Enumerates values (RegEnumValue) and subkeys (RegEnumKeyEx) of one key
// and then descends into every subkey.
bool ReadKey(HKEY hKey, const std::wstring& name, Key& out, size_t& skipped,
             int depth) {
    if (depth > kMaxDepth) return FailText("registry tree is too deep");
    out.name = name;

    DWORD subKeyCount = 0, maxSubKeyLen = 0, valueCount = 0;
    DWORD maxNameLen = 0, maxDataLen = 0;
    LONG rc = RegQueryInfoKeyW(hKey, nullptr, nullptr, nullptr, &subKeyCount,
        &maxSubKeyLen, nullptr, &valueCount, &maxNameLen, &maxDataLen,
        nullptr, nullptr);
    if (rc != ERROR_SUCCESS) {
        return Fail("RegQueryInfoKeyW", "read key information", rc);
    }

    std::vector<wchar_t> nameBuffer(maxNameLen + 1);
    std::vector<BYTE> dataBuffer(maxDataLen + 1);
    DWORD index = 0;
    for (;;) {
        DWORD nameLen = static_cast<DWORD>(nameBuffer.size());
        DWORD dataLen = static_cast<DWORD>(dataBuffer.size());
        DWORD type = 0;
        rc = RegEnumValueW(hKey, index, nameBuffer.data(), &nameLen, nullptr,
                           &type, dataBuffer.data(), &dataLen);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc == ERROR_MORE_DATA) {  // a value grew: enlarge and retry
            nameBuffer.resize(nameBuffer.size() * 2);
            dataBuffer.resize(std::max<size_t>(dataBuffer.size() * 2, dataLen));
            continue;
        }
        if (rc != ERROR_SUCCESS) {
            return Fail("RegEnumValueW", "enumerate values", rc);
        }
        if (TypeName(type) == nullptr || !SizeMatchesType(type, dataLen)) {
            ++skipped;  // unsupported type: not exported
        } else {
            Value value;
            value.name.assign(nameBuffer.data(), nameLen);
            value.type = type;
            value.data.assign(dataBuffer.begin(), dataBuffer.begin() + dataLen);
            out.values.push_back(value);
        }
        ++index;
    }

    std::vector<std::wstring> subNames;
    std::vector<wchar_t> keyBuffer(maxSubKeyLen + 1);
    index = 0;
    for (;;) {
        DWORD len = static_cast<DWORD>(keyBuffer.size());
        rc = RegEnumKeyExW(hKey, index, keyBuffer.data(), &len, nullptr,
                           nullptr, nullptr, nullptr);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc == ERROR_MORE_DATA) {
            keyBuffer.resize(keyBuffer.size() * 2);
            continue;
        }
        if (rc != ERROR_SUCCESS) {
            return Fail("RegEnumKeyExW", "enumerate subkeys", rc);
        }
        subNames.push_back(std::wstring(keyBuffer.data(), len));
        ++index;
    }

    for (const std::wstring& subName : subNames) {
        HKEY hSub = nullptr;
        rc = RegOpenKeyExW(hKey, subName.c_str(), 0, KEY_READ, &hSub);
        if (rc != ERROR_SUCCESS) {
            return Fail("RegOpenKeyExW", "open subkey", rc);
        }
        Key sub;
        const bool ok = ReadKey(hSub, subName, sub, skipped, depth + 1);
        RegCloseKey(hSub);
        if (!ok) return false;
        out.subkeys.push_back(sub);
    }

    // The enumeration order is not guaranteed, so sort for comparison.
    std::sort(out.values.begin(), out.values.end(),
              [](const Value& a, const Value& b) { return a.name < b.name; });
    std::sort(out.subkeys.begin(), out.subkeys.end(),
              [](const Key& a, const Key& b) { return a.name < b.name; });
    return true;
}

bool ReadBranch(const std::string& branch, Key& root, size_t& skipped) {
    if (!ValidBranch(branch)) return FailText("invalid branch name");
    HKEY hKey = nullptr;
    const LONG rc = RegOpenKeyExW(HKEY_CURRENT_USER,
        BranchPath(branch).c_str(), 0, KEY_READ, &hKey);
    if (rc != ERROR_SUCCESS) {
        return Fail("RegOpenKeyExW", "open branch " + branch, rc);
    }
    const bool ok = ReadKey(hKey, FromUtf8(branch), root, skipped, 0);
    RegCloseKey(hKey);
    return ok;
}

// ------------------------------------------------- writing the registry
bool WriteTree(HKEY hKey, const Key& key, int depth) {
    static const BYTE kEmpty = 0;
    if (depth > kMaxDepth) return FailText("registry tree is too deep");
    for (const Value& value : key.values) {
        const BYTE* data = value.data.empty() ? &kEmpty : value.data.data();
        const LONG rc = RegSetValueExW(hKey, value.name.c_str(), 0,
            value.type, data, static_cast<DWORD>(value.data.size()));
        if (rc != ERROR_SUCCESS) {
            return Fail("RegSetValueExW", "write value " + ToUtf8(value.name),
                        rc);
        }
    }
    for (const Key& sub : key.subkeys) {
        HKEY hSub = nullptr;
        DWORD disposition = 0;
        const LONG rc = RegCreateKeyExW(hKey, sub.name.c_str(), 0, nullptr,
            REG_OPTION_NON_VOLATILE, KEY_READ | KEY_WRITE, nullptr, &hSub,
            &disposition);
        if (rc != ERROR_SUCCESS) {
            return Fail("RegCreateKeyExW",
                        "create subkey " + ToUtf8(sub.name), rc);
        }
        const bool ok = WriteTree(hSub, sub, depth + 1);
        RegCloseKey(hSub);
        if (!ok) return false;
    }
    return true;
}

bool ClearBranch(const std::string& branch) {
    if (!ValidBranch(branch)) return FailText("invalid branch name");
    const LONG rc =
        RegDeleteTreeW(HKEY_CURRENT_USER, BranchPath(branch).c_str());
    if (rc != ERROR_SUCCESS && rc != ERROR_FILE_NOT_FOUND) {
        return Fail("RegDeleteTreeW", "clear branch " + branch, rc);
    }
    return true;
}

// Clears the branch and writes the whole model into it.
bool RestoreBranch(const std::string& branch, const Key& model) {
    if (!ClearBranch(branch)) return false;
    HKEY hKey = nullptr;
    DWORD disposition = 0;
    const LONG rc = RegCreateKeyExW(HKEY_CURRENT_USER,
        BranchPath(branch).c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
        KEY_READ | KEY_WRITE, nullptr, &hKey, &disposition);
    if (rc != ERROR_SUCCESS) {
        return Fail("RegCreateKeyExW", "create branch " + branch, rc);
    }
    const bool ok = WriteTree(hKey, model, 0);
    RegCloseKey(hKey);
    return ok;
}

// ------------------------------------------------------------- test data
struct Rng {  // splitmix64
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed) {}
    uint64_t Next() {
        state += 0x9E3779B97F4A7C15ull;
        uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
};

std::wstring Pad(size_t number, size_t width) {
    std::wstring text = std::to_wstring(number);
    while (text.size() < width) text.insert(text.begin(), L'0');
    return text;
}

Value MakeValue(size_t i, Rng& rng) {
    Value value;
    value.name = L"val_" + Pad(i, 4);
    switch (i % 4) {
        case 0: {
            std::wstring text = L"string value " + std::to_wstring(i);
            if (i % 7 == 0) text += L" \"quoted\" back\\slash\ttab";
            if (i % 11 == 0) text += L" caf\u00e9 \u0416\u0443\u043a";
            value.type = REG_SZ;
            value.data = BytesFromString(text);
            break;
        }
        case 1:
            value.type = REG_DWORD;
            value.data = BytesFromNumber(static_cast<uint32_t>(rng.Next()));
            break;
        case 2:
            value.type = REG_QWORD;
            value.data = BytesFromNumber(static_cast<uint64_t>(rng.Next()));
            break;
        default: {
            value.type = REG_BINARY;
            const size_t length = static_cast<size_t>(rng.Next() % 33);
            for (size_t k = 0; k < length; ++k) {
                value.data.push_back(static_cast<BYTE>(rng.Next() >> 24));
            }
            break;
        }
    }
    return value;
}

// Section_NN contains up to 4 keys Part_NN, every Part_NN holds 5 values.
Key BuildTestTree(size_t count) {
    Rng rng(kSeed);
    Key root;
    for (size_t i = 0; i < count; ++i) {
        const size_t part = i / kValuesPerKey;
        if (i % (kValuesPerKey * kKeysPerSection) == 0) {
            Key section;
            section.name = L"Section_" + Pad(part / kKeysPerSection, 2);
            root.subkeys.push_back(section);
        }
        Key& section = root.subkeys.back();
        if (i % kValuesPerKey == 0) {
            Key leaf;
            leaf.name = L"Part_" + Pad(part % kKeysPerSection, 2);
            section.subkeys.push_back(leaf);
        }
        section.subkeys.back().values.push_back(MakeValue(i, rng));
    }
    return root;
}

bool GenerateBranch(const std::string& branch, size_t count) {
    if (count == 0 || count > 100000) return FailText("count must be 1..100000");
    if (!RestoreBranch(branch, BuildTestTree(count))) return false;
    std::printf("Branch %s generated: %zu values\n", branch.c_str(), count);
    return true;
}

// ------------------------------------------------------------------ JSON
void AppendJsonString(std::string& out, const std::string& text) {
    out += '"';
    for (char ch : text) {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    static const char digits[] = "0123456789abcdef";
                    out += "\\u00";
                    out += digits[c >> 4];
                    out += digits[c & 0x0F];
                } else {
                    out += ch;
                }
        }
    }
    out += '"';
}

void AppendData(std::string& out, const Value& value) {
    switch (value.type) {
        case REG_SZ:
            AppendJsonString(out, ToUtf8(StringFromBytes(value.data)));
            break;
        case REG_DWORD: {
            uint32_t number = 0;
            std::memcpy(&number, value.data.data(), sizeof(number));
            out += std::to_string(number);  // fits a JSON number exactly
            break;
        }
        case REG_QWORD: {
            uint64_t number = 0;
            std::memcpy(&number, value.data.data(), sizeof(number));
            out += "\"" + std::to_string(number) + "\"";  // decimal string
            break;
        }
        default:  // REG_BINARY
            out += "\"" + HexEncode(value.data) + "\"";
    }
}

void AppendKey(std::string& out, const Key& key, int level) {
    const std::string pad(static_cast<size_t>(level) * 2, ' ');
    const std::string pad1(static_cast<size_t>(level + 1) * 2, ' ');
    const std::string pad2(static_cast<size_t>(level + 2) * 2, ' ');
    out += "{\n" + pad1 + "\"name\": ";
    AppendJsonString(out, ToUtf8(key.name));
    out += ",\n" + pad1 + "\"values\": [";
    if (key.values.empty()) {
        out += "],\n";
    } else {
        out += "\n";
        for (size_t i = 0; i < key.values.size(); ++i) {
            const Value& value = key.values[i];
            out += pad2 + "{\"name\": ";
            AppendJsonString(out, ToUtf8(value.name));
            out += std::string(", \"type\": \"") + TypeName(value.type) +
                   "\", \"data\": ";
            AppendData(out, value);
            out += i + 1 < key.values.size() ? "},\n" : "}\n";
        }
        out += pad1 + "],\n";
    }
    out += pad1 + "\"subkeys\": [";
    if (key.subkeys.empty()) {
        out += "]\n";
    } else {
        out += "\n";
        for (size_t i = 0; i < key.subkeys.size(); ++i) {
            out += pad2;
            AppendKey(out, key.subkeys[i], level + 2);
            out += i + 1 < key.subkeys.size() ? ",\n" : "\n";
        }
        out += pad1 + "]\n";
    }
    out += pad + "}";
}

std::string BuildJson(const Key& root) {
    std::string out = "{\n  \"format\": \"registry-export\",\n";
    out += "  \"version\": 1,\n  \"root\": ";
    AppendKey(out, root, 1);
    out += "\n}\n";
    return out;
}

struct Json {
    enum Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Null;
    std::string text;                // string contents or number literal
    std::vector<std::string> names;  // member names (objects only)
    std::vector<Json> items;         // array elements or member values

    const Json* Find(const std::string& name) const {
        for (size_t i = 0; i < names.size(); ++i) {
            if (names[i] == name) return &items[i];
        }
        return nullptr;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& text) : s_(text), pos_(0) {}

    Json Parse() {
        Json value = ParseValue(0);
        SkipSpace();
        if (pos_ != s_.size()) Error("unexpected data after the document");
        return value;
    }

private:
    const std::string& s_;
    size_t pos_;

    void Error(const std::string& what) const {
        throw std::runtime_error("JSON error at offset " +
                                 std::to_string(pos_) + ": " + what);
    }
    char Peek() const { return pos_ < s_.size() ? s_[pos_] : '\0'; }
    void SkipSpace() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\n' ||
                                    s_[pos_] == '\r' || s_[pos_] == '\t')) {
            ++pos_;
        }
    }
    void Expect(char c) {
        if (Peek() != c) Error(std::string("expected '") + c + "'");
        ++pos_;
    }

    uint32_t ParseHex4() {
        if (pos_ + 4 > s_.size()) Error("short \\u escape");
        uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const int digit = HexDigit(s_[pos_++]);
            if (digit < 0) Error("bad \\u escape");
            value = value * 16 + static_cast<uint32_t>(digit);
        }
        return value;
    }

    std::string ParseString() {
        Expect('"');
        std::string out;
        for (;;) {
            if (pos_ >= s_.size()) Error("unterminated string");
            const unsigned char c = static_cast<unsigned char>(s_[pos_++]);
            if (c == '"') return out;
            if (c < 0x20) Error("control character in string");
            if (c != '\\') {
                out += static_cast<char>(c);
                continue;
            }
            if (pos_ >= s_.size()) Error("unterminated escape");
            const char e = s_[pos_++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    uint32_t cp = ParseHex4();
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (s_.compare(pos_, 2, "\\u") != 0) Error("lone surrogate");
                        pos_ += 2;
                        const uint32_t low = ParseHex4();
                        if (low < 0xDC00 || low > 0xDFFF) Error("bad surrogate pair");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        Error("lone surrogate");
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default: Error("unknown escape");
            }
        }
    }

    Json ParseValue(int depth) {
        if (depth > 3 * kMaxDepth) Error("document is nested too deeply");
        SkipSpace();
        if (pos_ >= s_.size()) Error("unexpected end of document");
        Json value;
        const char c = s_[pos_];
        if (c == '{') {
            ++pos_;
            value.kind = Json::Object;
            SkipSpace();
            if (Peek() == '}') { ++pos_; return value; }
            for (;;) {
                SkipSpace();
                if (Peek() != '"') Error("member name expected");
                value.names.push_back(ParseString());
                SkipSpace();
                Expect(':');
                value.items.push_back(ParseValue(depth + 1));
                SkipSpace();
                if (Peek() == ',') { ++pos_; continue; }
                Expect('}');
                return value;
            }
        }
        if (c == '[') {
            ++pos_;
            value.kind = Json::Array;
            SkipSpace();
            if (Peek() == ']') { ++pos_; return value; }
            for (;;) {
                value.items.push_back(ParseValue(depth + 1));
                SkipSpace();
                if (Peek() == ',') { ++pos_; continue; }
                Expect(']');
                return value;
            }
        }
        if (c == '"') {
            value.kind = Json::String;
            value.text = ParseString();
            return value;
        }
        if (s_.compare(pos_, 4, "true") == 0) {
            pos_ += 4; value.kind = Json::Bool; value.text = "true"; return value;
        }
        if (s_.compare(pos_, 5, "false") == 0) {
            pos_ += 5; value.kind = Json::Bool; value.text = "false"; return value;
        }
        if (s_.compare(pos_, 4, "null") == 0) {
            pos_ += 4; return value;
        }
        const size_t begin = pos_;
        while (pos_ < s_.size() &&
               s_[pos_] != '\0' &&
               std::strchr("+-.eE0123456789", s_[pos_]) != nullptr) {
            ++pos_;
        }
        if (pos_ == begin) Error("unexpected character");
        value.kind = Json::Number;
        value.text = s_.substr(begin, pos_ - begin);
        return value;
    }
};

Value ValueFromJson(const Json& json) {
    const Json* name = json.Find("name");
    const Json* type = json.Find("type");
    const Json* data = json.Find("data");
    if (json.kind != Json::Object || !name || name->kind != Json::String ||
        !type || type->kind != Json::String || !data) {
        throw std::runtime_error("value needs name, type and data");
    }
    Value value;
    value.name = FromUtf8(name->text);
    if (type->text == "REG_SZ") {
        if (data->kind != Json::String) throw std::runtime_error("REG_SZ data");
        value.type = REG_SZ;
        value.data = BytesFromString(FromUtf8(data->text));
    } else if (type->text == "REG_DWORD") {
        uint64_t number = 0;
        if (data->kind != Json::Number || !ParseU64(data->text, number) ||
            number > 0xFFFFFFFFull) {
            throw std::runtime_error("REG_DWORD data out of range");
        }
        value.type = REG_DWORD;
        value.data = BytesFromNumber(static_cast<uint32_t>(number));
    } else if (type->text == "REG_QWORD") {
        uint64_t number = 0;
        if (data->kind != Json::String || !ParseU64(data->text, number)) {
            throw std::runtime_error("REG_QWORD data out of range");
        }
        value.type = REG_QWORD;
        value.data = BytesFromNumber(number);
    } else if (type->text == "REG_BINARY") {
        if (data->kind != Json::String) throw std::runtime_error("REG_BINARY data");
        value.type = REG_BINARY;
        value.data = HexDecode(data->text);
    } else {
        throw std::runtime_error("unsupported type " + type->text);
    }
    return value;
}

Key KeyFromJson(const Json& json, bool isRoot, int depth) {
    if (depth > kMaxDepth) throw std::runtime_error("tree is too deep");
    const Json* name = json.Find("name");
    const Json* values = json.Find("values");
    const Json* subkeys = json.Find("subkeys");
    if (json.kind != Json::Object || !name || name->kind != Json::String ||
        !values || values->kind != Json::Array || !subkeys ||
        subkeys->kind != Json::Array) {
        throw std::runtime_error("key needs name, values and subkeys");
    }
    Key key;
    key.name = FromUtf8(name->text);
    if (!isRoot && (key.name.empty() ||
                    key.name.find(L'\\') != std::wstring::npos)) {
        throw std::runtime_error("bad subkey name");
    }
    for (const Json& item : values->items) {
        key.values.push_back(ValueFromJson(item));
    }
    for (const Json& item : subkeys->items) {
        key.subkeys.push_back(KeyFromJson(item, false, depth + 1));
    }
    return key;
}

// ------------------------------------------------------------ file access
bool EnsureResultsDir() {
    if (CreateDirectoryA(kResultsDir, nullptr)) return true;
    const DWORD error = GetLastError();
    if (error == ERROR_ALREADY_EXISTS) return true;
    return Fail("CreateDirectoryA", "create results folder",
                static_cast<LONG>(error));
}

bool SaveTextFile(const std::string& path, const std::string& text) {
    std::ofstream file(path.c_str(), std::ios::binary | std::ios::trunc);
    if (!file) return FailText("cannot open " + path + " for writing");
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    if (!file) return FailText("cannot write " + path);
    return true;
}

bool LoadTextFile(const std::string& path, std::string& text) {
    std::ifstream file(path.c_str(), std::ios::binary);
    if (!file) return FailText("cannot open " + path);
    std::ostringstream buffer;
    buffer << file.rdbuf();
    text = buffer.str();
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);  // BOM
    return true;
}

// ----------------------------------------------------- export and import
struct ExportInfo {
    Counts counts;
    size_t skipped = 0;
    size_t bytes = 0;
};

bool ExportBranch(const std::string& branch, const std::string& path,
                  ExportInfo& info) {
    Key root;
    info = ExportInfo();
    if (!ReadBranch(branch, root, info.skipped)) return false;
    CountTree(root, info.counts);
    std::string json;
    try {
        json = BuildJson(root);
    } catch (const std::exception& e) {
        return FailText(e.what());
    }
    if (!EnsureResultsDir() || !SaveTextFile(path, json)) return false;
    info.bytes = json.size();
    return true;
}

bool ImportBranch(const std::string& path, const std::string& branch,
                  Counts& counts) {
    if (!ValidBranch(branch)) return FailText("invalid branch name");
    std::string text;
    if (!LoadTextFile(path, text)) return false;
    Key model;
    try {
        const Json document = JsonParser(text).Parse();
        const Json* format = document.Find("format");
        const Json* version = document.Find("version");
        const Json* root = document.Find("root");
        if (!format || format->text != "registry-export" || !version ||
            version->text != "1" || !root) {
            return FailText("not a registry-export version 1 file");
        }
        model = KeyFromJson(*root, true, 0);
    } catch (const std::exception& e) {
        return FailText(std::string(e.what()) + " (" + path + ")");
    }
    counts = Counts();
    CountTree(model, counts);
    return RestoreBranch(branch, model);
}

// ------------------------------------------------------------- comparison
struct Diff {
    Counts a, b;
    size_t structure = 0, types = 0, data = 0;
    std::vector<std::string> notes;
    bool Same() const { return structure == 0 && types == 0 && data == 0; }
};

void AddNote(Diff& diff, const std::string& note) {
    if (diff.notes.size() < 10) diff.notes.push_back(note);
}

void CompareKeys(const Key& a, const Key& b, const std::string& path,
                 Diff& diff) {
    size_t i = 0, j = 0;
    while (i < a.values.size() || j < b.values.size()) {
        const bool onlyA = j >= b.values.size() ||
            (i < a.values.size() && a.values[i].name < b.values[j].name);
        const bool onlyB = !onlyA && (i >= a.values.size() ||
            b.values[j].name < a.values[i].name);
        if (onlyA) {
            ++diff.structure;
            AddNote(diff, "value only in A: " + path + " : " +
                          ToUtf8(a.values[i++].name));
        } else if (onlyB) {
            ++diff.structure;
            AddNote(diff, "value only in B: " + path + " : " +
                          ToUtf8(b.values[j++].name));
        } else {
            const Value& x = a.values[i++];
            const Value& y = b.values[j++];
            if (x.type != y.type) {
                ++diff.types;
                AddNote(diff, "type differs: " + path + " : " + ToUtf8(x.name));
            } else if (x.data != y.data) {
                ++diff.data;
                AddNote(diff, "data differs: " + path + " : " + ToUtf8(x.name));
            }
        }
    }
    i = j = 0;
    while (i < a.subkeys.size() || j < b.subkeys.size()) {
        const bool onlyA = j >= b.subkeys.size() ||
            (i < a.subkeys.size() && a.subkeys[i].name < b.subkeys[j].name);
        const bool onlyB = !onlyA && (i >= a.subkeys.size() ||
            b.subkeys[j].name < a.subkeys[i].name);
        if (onlyA) {
            ++diff.structure;
            AddNote(diff, "key only in A: " + path + "\\" +
                          ToUtf8(a.subkeys[i++].name));
        } else if (onlyB) {
            ++diff.structure;
            AddNote(diff, "key only in B: " + path + "\\" +
                          ToUtf8(b.subkeys[j++].name));
        } else {
            CompareKeys(a.subkeys[i], b.subkeys[j],
                        path + "\\" + ToUtf8(a.subkeys[i].name), diff);
            ++i;
            ++j;
        }
    }
}

Diff CompareTrees(const Key& a, const Key& b) {
    Diff diff;
    CountTree(a, diff.a);
    CountTree(b, diff.b);
    CompareKeys(a, b, "", diff);
    return diff;
}

void PrintDiff(const Diff& diff) {
    std::printf("A: %zu keys, %zu values; B: %zu keys, %zu values\n",
                diff.a.keys, diff.a.values, diff.b.keys, diff.b.values);
    std::printf("structure differences: %zu, type differences: %zu, "
                "data differences: %zu\n", diff.structure, diff.types,
                diff.data);
    for (const std::string& note : diff.notes) {
        std::printf("  %s\n", note.c_str());
    }
    std::printf(diff.Same() ? "RESULT: branches are identical\n"
                            : "RESULT: branches differ\n");
}

bool CompareBranches(const std::string& nameA, const std::string& nameB,
                     Diff& diff) {
    Key a, b;
    size_t skipped = 0;
    if (!ReadBranch(nameA, a, skipped) || !ReadBranch(nameB, b, skipped)) {
        return false;
    }
    diff = CompareTrees(a, b);
    return true;
}

// ----------------------------------------------------------- measurements
class Stopwatch {
public:
    Stopwatch() {
        QueryPerformanceFrequency(&frequency_);
        QueryPerformanceCounter(&start_);
    }
    double ElapsedMs() const {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return 1000.0 * static_cast<double>(now.QuadPart - start_.QuadPart) /
               static_cast<double>(frequency_.QuadPart);
    }

private:
    LARGE_INTEGER frequency_;
    LARGE_INTEGER start_;
};

bool AppendCsv(const std::string& path, const std::string& header,
               const std::string& row) {
    bool needHeader;
    {
        std::ifstream probe(path.c_str(), std::ios::binary);
        needHeader = !probe || probe.peek() == std::ifstream::traits_type::eof();
    }
    std::ofstream file(path.c_str(), std::ios::app);
    if (!file) return FailText("cannot open " + path);
    if (needHeader) file << header << "\n";
    file << row << "\n";
    file.close();
    return !!file;
}

struct Experiment {
    size_t count = 0;
    int run = 0;
    Counts counts;
    size_t jsonBytes = 0;
    double exportMs = 0.0, importMs = 0.0;
    Diff diff;
    bool valid = false;
};

bool RunExperiment(size_t count, int run, Experiment& r) {
    r = Experiment();
    r.count = count;
    r.run = run;
    const std::string file =
        std::string(kResultsDir) + "/export_" + std::to_string(count) + ".json";

    if (!GenerateBranch("Source", count)) return false;
    Key before;
    size_t skipped = 0;
    if (!ReadBranch("Source", before, skipped)) return false;  // state before export

    ExportInfo info;
    Stopwatch exportTimer;
    if (!ExportBranch("Source", file, info)) return false;
    r.exportMs = exportTimer.ElapsedMs();

    Counts imported;
    Stopwatch importTimer;
    if (!ImportBranch(file, "Target", imported)) return false;
    r.importMs = importTimer.ElapsedMs();

    Key after;
    if (!ReadBranch("Target", after, skipped)) return false;  // after restore
    r.diff = CompareTrees(before, after);
    r.counts = info.counts;
    r.jsonBytes = info.bytes;
    r.valid = r.diff.Same() && info.skipped == 0 &&
              info.counts.values == count && r.diff.b.values == count;

    char row[256];
    std::snprintf(row, sizeof(row), "%zu,%d,%zu,%zu,%zu,%.3f,%.3f,%zu,%zu,%zu,%d",
                  count, run, r.counts.keys, r.counts.values, r.jsonBytes,
                  r.exportMs, r.importMs, r.diff.structure, r.diff.types,
                  r.diff.data, r.valid ? 1 : 0);
    return AppendCsv(std::string(kResultsDir) + "/experiment.csv",
        "count,run,keys,values,json_bytes,export_ms,import_ms,"
        "structure_diff,type_diff,data_diff,valid", row);
}

// Control: the comparison must notice deliberate damage to the restored tree.
bool Tamper(int kind, const Key& before) {
    HKEY hTarget = nullptr;
    LONG rc = RegOpenKeyExW(HKEY_CURRENT_USER, BranchPath("Target").c_str(), 0,
                            KEY_ALL_ACCESS, &hTarget);
    if (rc != ERROR_SUCCESS) return Fail("RegOpenKeyExW", "open Target", rc);
    bool ok = true;
    if (kind == 4) {
        rc = RegDeleteTreeW(hTarget, L"Section_00\\Part_03");
        if (rc != ERROR_SUCCESS) ok = Fail("RegDeleteTreeW", "delete key", rc);
    } else {
        HKEY hLeaf = nullptr;
        rc = RegOpenKeyExW(hTarget, L"Section_00\\Part_00", 0, KEY_SET_VALUE,
                           &hLeaf);
        if (rc != ERROR_SUCCESS) {
            RegCloseKey(hTarget);
            return Fail("RegOpenKeyExW", "open leaf key", rc);
        }
        if (kind == 1) {  // change the content of a DWORD value
            uint32_t number = 0;
            const Value& original = before.subkeys.at(0).subkeys.at(0).values.at(1);
            std::memcpy(&number, original.data.data(), sizeof(number));
            const std::vector<BYTE> bytes = BytesFromNumber(number ^ 1u);
            rc = RegSetValueExW(hLeaf, L"val_0001", 0, REG_DWORD, bytes.data(), 4);
        } else if (kind == 2) {  // same name, other type
            const std::vector<BYTE> bytes = BytesFromNumber<uint64_t>(0);
            rc = RegSetValueExW(hLeaf, L"val_0001", 0, REG_QWORD, bytes.data(), 8);
        } else if (kind == 3) {  // remove a value
            rc = RegDeleteValueW(hLeaf, L"val_0003");
        } else {  // kind 5: add an extra value
            const std::vector<BYTE> bytes = BytesFromNumber<uint32_t>(7);
            rc = RegSetValueExW(hLeaf, L"extra_value", 0, REG_DWORD, bytes.data(), 4);
        }
        if (rc != ERROR_SUCCESS) ok = Fail("registry call", "damage Target", rc);
        RegCloseKey(hLeaf);
    }
    RegCloseKey(hTarget);
    return ok;
}

bool RunControl() {
    struct Case { const char* title; size_t s, t, d; };
    const Case cases[] = {
        {"no damage", 0, 0, 0},       {"value content changed", 0, 0, 1},
        {"value type changed", 0, 1, 0}, {"value deleted", 1, 0, 0},
        {"key deleted", 1, 0, 0},     {"extra value added", 1, 0, 0}};
    const std::string file = std::string(kResultsDir) + "/control.json";
    if (!GenerateBranch("Source", 20)) return false;
    Key before;
    size_t skipped = 0;
    ExportInfo info;
    if (!ReadBranch("Source", before, skipped) ||
        !ExportBranch("Source", file, info)) {
        return false;
    }
    bool all = true;
    std::printf("\nControl experiment (20 values, deliberate damage):\n");
    for (int k = 0; k < 6; ++k) {
        Counts counts;
        Key after;
        if (!ImportBranch(file, "Target", counts)) return false;
        if (k > 0 && !Tamper(k, before)) return false;
        if (!ReadBranch("Target", after, skipped)) return false;
        const Diff d = CompareTrees(before, after);
        const bool ok = d.structure == cases[k].s && d.types == cases[k].t &&
                        d.data == cases[k].d;
        all = all && ok;
        std::printf("  %-24s structure=%zu types=%zu data=%zu  %s\n",
                    cases[k].title, d.structure, d.types, d.data,
                    ok ? "detected as expected" : "MISMATCH");
        char row[256];
        std::snprintf(row, sizeof(row), "%s,%zu,%zu,%zu,%zu,%zu,%zu,%d",
                      cases[k].title, cases[k].s, cases[k].t, cases[k].d,
                      d.structure, d.types, d.data, ok ? 1 : 0);
        if (!AppendCsv(std::string(kResultsDir) + "/control.csv",
                "case,expected_structure,expected_types,expected_data,"
                "structure_diff,type_diff,data_diff,valid", row)) {
            return false;
        }
    }
    return all;
}

bool RunAllExperiments() {
    if (!EnsureResultsDir()) return false;
    std::remove((std::string(kResultsDir) + "/experiment.csv").c_str());
    std::remove((std::string(kResultsDir) + "/control.csv").c_str());
    const size_t sizes[] = {20, 100, 300};
    bool all = true;
    std::printf("%6s %4s %5s %7s %10s %10s %6s\n", "values", "run", "keys",
                "bytes", "export ms", "import ms", "valid");
    for (size_t count : sizes) {
        for (int run = 1; run <= 3; ++run) {
            Experiment r;
            if (!RunExperiment(count, run, r)) return false;
            all = all && r.valid;
            std::printf("%6zu %4d %5zu %7zu %10.3f %10.3f %6s\n", r.count,
                        r.run, r.counts.keys, r.jsonBytes, r.exportMs,
                        r.importMs, r.valid ? "yes" : "NO");
        }
    }
    all = RunControl() && all;
    std::printf("\nOVERALL: %s\n", all ? "all checks passed" : "CHECKS FAILED");
    return all;
}

// ------------------------------------------------------------ user interface
void PrintUsage() {
    std::printf(
        "Usage:\n"
        "  RegExport gen <branch> <count>      generate a test branch\n"
        "  RegExport export <branch> <file>    branch -> JSON\n"
        "  RegExport import <file> <branch>    JSON -> branch (cleared first)\n"
        "  RegExport verify <branchA> <branchB>  compare two branches\n"
        "  RegExport experiments               20, 100, 300 values + control\n"
        "  RegExport clean                     delete HKCU\\%ls entirely\n"
        "  RegExport                           interactive menu\n",
        kLabRoot);
}

bool ParseCount(const std::string& text, size_t& count) {
    uint64_t number = 0;
    if (!ParseU64(text, number) || number == 0 || number > 100000) {
        return FailText("count must be a number from 1 to 100000");
    }
    count = static_cast<size_t>(number);
    return true;
}

bool CleanAll() {
    const LONG rc = RegDeleteTreeW(HKEY_CURRENT_USER, kLabRoot);
    if (rc != ERROR_SUCCESS && rc != ERROR_FILE_NOT_FOUND) {
        return Fail("RegDeleteTreeW", "delete lab registry tree", rc);
    }
    std::printf("HKCU\\%ls deleted\n", kLabRoot);
    return true;
}

bool DoExport(const std::string& branch, const std::string& file) {
    ExportInfo info;
    if (!ExportBranch(branch, file, info)) return false;
    std::printf("Exported %s -> %s: %zu keys, %zu values, %zu bytes, "
                "skipped %zu\n", branch.c_str(), file.c_str(), info.counts.keys,
                info.counts.values, info.bytes, info.skipped);
    return true;
}

bool DoImport(const std::string& file, const std::string& branch) {
    Counts counts;
    if (!ImportBranch(file, branch, counts)) return false;
    std::printf("Imported %s -> %s: %zu keys, %zu values\n", file.c_str(),
                branch.c_str(), counts.keys, counts.values);
    return true;
}

bool DoVerify(const std::string& a, const std::string& b) {
    Diff diff;
    if (!CompareBranches(a, b, diff)) return false;
    PrintDiff(diff);
    return diff.Same();
}

std::string Ask(const char* prompt, const std::string& fallback) {
    std::cout << prompt << " [" << fallback << "]: ";
    std::string line;
    if (!std::getline(std::cin, line) || line.empty()) return fallback;
    return line;
}

int RunMenu() {
    for (;;) {
        std::cout << "\n1 - generate branch with test values\n"
                     "2 - export branch to JSON\n"
                     "3 - import JSON into branch\n"
                     "4 - compare two branches\n"
                     "5 - run all experiments (20, 100, 300 values)\n"
                     "6 - delete the whole lab registry tree\n"
                     "0 - exit\n> ";
        std::string choice;
        if (!std::getline(std::cin, choice) || choice == "0") return 0;
        size_t count = 0;
        if (choice == "1") {
            const std::string text = Ask("Number of values", "20");
            const std::string branch = Ask("Branch", "Source");
            if (ParseCount(text, count)) GenerateBranch(branch, count);
        } else if (choice == "2") {
            const std::string branch = Ask("Branch", "Source");
            const std::string file = Ask("JSON file", "results/export.json");
            DoExport(branch, file);
        } else if (choice == "3") {
            const std::string file = Ask("JSON file", "results/export.json");
            const std::string branch = Ask("Branch", "Target");
            DoImport(file, branch);
        } else if (choice == "4") {
            const std::string a = Ask("Branch A", "Source");
            const std::string b = Ask("Branch B", "Target");
            DoVerify(a, b);
        } else if (choice == "5") {
            RunAllExperiments();
        } else if (choice == "6") {
            CleanAll();
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) return RunMenu();
        const std::string command = argv[1];
        bool ok = false;
        size_t count = 0;
        if (command == "gen" && argc == 4) {
            ok = ParseCount(argv[3], count) && GenerateBranch(argv[2], count);
        } else if (command == "export" && argc == 4) {
            ok = DoExport(argv[2], argv[3]);
        } else if (command == "import" && argc == 4) {
            ok = DoImport(argv[2], argv[3]);
        } else if (command == "verify" && argc == 4) {
            ok = DoVerify(argv[2], argv[3]);
        } else if (command == "experiments" && argc == 2) {
            ok = RunAllExperiments();
        } else if (command == "clean" && argc == 2) {
            ok = CleanAll();
        } else {
            PrintUsage();
            return 2;
        }
        return ok ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ERROR: %s\n", e.what());
        return 1;
    }
}
