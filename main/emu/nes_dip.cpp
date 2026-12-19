#include "emu/nes_dip.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace emu {

namespace {

bool isSpace(char c) {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

bool equalNoCase(const std::string& word, const char* lower) {
    size_t i = 0;
    for (; i < word.size() && lower[i]; ++i) {
        const char c = word[i] >= 'A' && word[i] <= 'Z' ? static_cast<char>(word[i] + 32) : word[i];
        if (c != lower[i]) {
            return false;
        }
    }
    return i == word.size() && !lower[i];
}

// "0x1F" or "31"; anything else is 0, as in puNES.
uint32_t toUint(const std::string& word) {
    const bool hex = word.size() > 2 && word[0] == '0' && (word[1] == 'x' || word[1] == 'X');
    const char* begin = word.c_str() + (hex ? 2 : 0);
    char* end = nullptr;
    const unsigned long value = std::strtoul(begin, &end, hex ? 16 : 10);
    return end != begin && *end == '\0' ? static_cast<uint32_t>(value) : 0;
}

// Words from `first` on, joined by single spaces, without quotation marks.
std::string joinName(const std::vector<std::string>& words, size_t first) {
    std::string name;
    for (size_t i = first; i < words.size(); ++i) {
        if (i > first) {
            name += ' ';
        }
        for (const char c : words[i]) {
            if (c != '"') {
                name += c;
            }
        }
    }
    return name;
}

// Splits the line into words; stops early unless the first word is wanted.
void splitLine(const char* line, size_t size, std::vector<std::string>& words) {
    words.clear();
    size_t i = 0;
    while (i < size) {
        while (i < size && isSpace(line[i])) {
            ++i;
        }
        const size_t start = i;
        while (i < size && !isSpace(line[i])) {
            ++i;
        }
        if (i > start) {
            words.emplace_back(line + start, i - start);
        }
    }
}

// The first word of a line without copying it.
char firstChar(const char* line, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        if (!isSpace(line[i])) {
            return line[i];
        }
    }
    return '\0';
}

} // namespace

bool NesDip::load(const char* cfg, size_t size, uint32_t prg_crc32) {
    clear();
    size_t pos = 0;
    if (size >= 3 && std::memcmp(cfg, "\xEF\xBB\xBF", 3) == 0) {
        pos = 3;
    }

    // All crc lines of a game precede its settings, but as in puNES the game ends only at the
    // next "game name" line. Settings of other games are skipped without storing them.
    bool in_game = false;
    bool found = false;
    bool in_setting = false;
    std::vector<std::string> words;
    while (pos < size && cfg[pos] != '\0') {
        const char* line = cfg + pos;
        const char* newline = static_cast<const char*>(std::memchr(line, '\n', size - pos));
        const size_t length = newline ? static_cast<size_t>(newline - line) : size - pos;
        pos += length + 1;

        const char first = firstChar(line, length);
        const bool game_or_crc = first == 'g' || first == 'G' || first == 'c';
        if (first == '\0' || first == '#' || first == ';' || (!found && !game_or_crc)) {
            continue;
        }
        splitLine(line, length, words);
        if (words.size() < 2) {
            continue;
        }
        if (equalNoCase(words[0], "game") && equalNoCase(words[1], "name")) {
            if (found) {
                break;
            }
            in_game = words.size() >= 3;
        } else if (!in_game) {
            continue;
        } else if (words[0] == "crc") {
            found = found || toUint(words[1]) == prg_crc32;
        } else if (!found) {
            continue;
        } else if (equalNoCase(words[0], "setting") && equalNoCase(words[1], "mask")) {
            if (in_setting && settings_.back().choices.empty()) {
                settings_.pop_back();
            }
            in_setting = words.size() >= 7 && words[3] == "default" && words[5] == "name";
            if (in_setting) {
                settings_.push_back({toUint(words[2]), toUint(words[4]), joinName(words, 6), {}});
            }
        } else if (in_setting && equalNoCase(words[0], "choice") && equalNoCase(words[1], "value") &&
                   words.size() >= 5 && words[3] == "name") {
            settings_.back().choices.push_back({toUint(words[2]), joinName(words, 4)});
        }
    }
    if (!settings_.empty() && settings_.back().choices.empty()) {
        settings_.pop_back();
    }
    return found;
}

uint32_t NesDip::defaultValue() const {
    uint32_t value = 0;
    for (const Setting& setting : settings_) {
        for (const Choice& choice : setting.choices) {
            if (choice.value == setting.default_value) {
                value = (value & ~setting.mask) | choice.value;
                break;
            }
        }
    }
    return value;
}

uint32_t NesDip::sanitize(uint32_t value) const {
    uint32_t result = defaultValue();
    for (const Setting& setting : settings_) {
        for (const Choice& choice : setting.choices) {
            if (choice.value == (value & setting.mask)) {
                result = (result & ~setting.mask) | choice.value;
                break;
            }
        }
    }
    return result;
}

int NesDip::menuCount() const {
    int count = 0;
    for (const Setting& setting : settings_) {
        count += setting.choices.size() >= 2 ? 1 : 0;
    }
    return count;
}

const NesDip::Setting* NesDip::menuSetting(int index) const {
    for (const Setting& setting : settings_) {
        if (setting.choices.size() >= 2 && index-- == 0) {
            return &setting;
        }
    }
    return nullptr;
}

const NesDip::Choice* NesDip::currentChoice(int index, uint32_t value) const {
    const Setting* setting = menuSetting(index);
    if (setting) {
        for (const Choice& choice : setting->choices) {
            if (choice.value == (value & setting->mask)) {
                return &choice;
            }
        }
    }
    return nullptr;
}

uint32_t NesDip::step(int index, int dir, uint32_t value) const {
    const Setting* setting = menuSetting(index);
    if (!setting) {
        return value;
    }
    const int count = static_cast<int>(setting->choices.size());
    int current = dir > 0 ? -1 : 0; // an unknown value goes to the first or the last choice
    for (int i = 0; i < count; ++i) {
        if (setting->choices[i].value == (value & setting->mask)) {
            current = i;
            break;
        }
    }
    const int next = (current + (dir > 0 ? 1 : count - 1)) % count;
    return (value & ~setting->mask) | setting->choices[next].value;
}

bool NesDip::parseIni(const char* text, uint32_t& value) {
    static constexpr char kKey[] = "value=0x";
    const char* key = std::strstr(text, kKey);
    if (!key || (key != text && key[-1] != '\n')) {
        return false;
    }
    key += sizeof(kKey) - 1;
    uint32_t result = 0;
    int digits = 0;
    for (; digits < 9; ++digits) {
        const char c = key[digits];
        int digit = 0;
        if (c >= '0' && c <= '9') {
            digit = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            digit = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            digit = c - 'A' + 10;
        } else {
            break;
        }
        result = (result << 4) | static_cast<uint32_t>(digit);
    }
    if (digits == 0 || digits > 8 || (key[digits] != '\0' && !isSpace(key[digits]))) {
        return false;
    }
    value = result;
    return true;
}

std::string NesDip::formatIni(uint32_t value) {
    char text[24];
    std::snprintf(text, sizeof(text), "value=0x%08X\n", static_cast<unsigned>(value));
    return text;
}

std::string NesDip::displayText(const std::string& utf8, uint32_t value, size_t max_chars) {
    std::string text;
    bool dropped = false;
    size_t visible = 0;
    for (const char c : utf8) {
        if (c < 0x20 || c > 0x7E) {
            dropped = true;
        } else if (c != ' ' || (!text.empty() && text.back() != ' ')) {
            text += c;
            visible += c != ' ' ? 1 : 0;
        }
    }
    while (!text.empty() && text.back() == ' ') {
        text.pop_back();
    }
    if (text.empty() || (dropped && visible < 3)) {
        char hex[16];
        std::snprintf(hex, sizeof(hex), "0x%02X", static_cast<unsigned>(value));
        text = hex;
    }
    if (text.size() > max_chars) {
        text = max_chars > 3 ? text.substr(0, max_chars - 3) + "..." : text.substr(0, max_chars);
    }
    return text;
}

} // namespace emu
