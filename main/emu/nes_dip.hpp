#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace emu {

// DIP switch definitions of one game, read from dip.cfg of puNES. No ESP-IDF includes.
class NesDip {
public:
    struct Choice {
        uint32_t value;
        std::string name;
    };
    struct Setting {
        uint32_t mask;
        uint32_t default_value;
        std::string name;
        std::vector<Choice> choices;
    };

    // Looks up the game by the CRC32 of its PRG-ROM. Returns false and becomes empty if unknown.
    bool load(const char* cfg, size_t size, uint32_t prg_crc32);
    void clear() { settings_.clear(); }

    const std::vector<Setting>& settings() const { return settings_; }

    uint32_t defaultValue() const;
    // Replaces the bits of every setting that are not one of its choices by its default and
    // clears all bits outside the masks.
    uint32_t sanitize(uint32_t value) const;

    // Settings with two or more choices; `index` below counts only these.
    int menuCount() const;
    const Setting* menuSetting(int index) const;
    const Choice* currentChoice(int index, uint32_t value) const;
    // Next (+1) or previous (-1) choice, wrapping around. Returns the new DIP value.
    uint32_t step(int index, int dir, uint32_t value) const;

    // Contents of <PRG CRC32>.ini
    static bool parseIni(const char* text, uint32_t& value);
    static std::string formatIni(uint32_t value);

    // ASCII text of at most `max_chars`, shortened with "...". If fewer than 3 ASCII characters
    // remain of a text that had others, returns `value` in hex.
    static std::string displayText(const std::string& utf8, uint32_t value, size_t max_chars);

private:
    std::vector<Setting> settings_;
};

} // namespace emu
