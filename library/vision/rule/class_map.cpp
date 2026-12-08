#include "class_map.h"

#include <array>
#include <utility>

namespace {
struct RoleName {
    ClassRole role;
    std::string_view name;
};

constexpr std::array<RoleName, 5> roleNames{{
    {ClassRole::Person, "person"},
    {ClassRole::Helmet, "helmet"},
    {ClassRole::NoHelmet, "no_helmet"},
    {ClassRole::Vest, "vest"},
    {ClassRole::NoVest, "no_vest"},
}};

bool isNameChar(char letter) {
    return (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') ||
           (letter >= '0' && letter <= '9') || letter == '_' || letter == '-';
}

bool validName(const std::string& name) {
    if (name.empty() || name.size() > maxClassNameChars) {
        return false;
    }
    for (const char letter : name) {
        if (!isNameChar(letter)) {
            return false;
        }
    }
    return true;
}

std::string_view roleText(ClassRole role) {
    for (const RoleName& entry : roleNames) {
        if (entry.role == role) {
            return entry.name;
        }
    }
    return "none";
}

} // namespace

std::optional<ClassRole> parseClassRole(std::string_view text) {
    for (const RoleName& entry : roleNames) {
        if (entry.name == text) {
            return entry.role;
        }
    }
    return std::nullopt;
}

std::vector<ClassSpec> defaultClassSpecs() {
    return {{"Helmet", ClassRole::Helmet},       {"NoHelmet", ClassRole::NoHelmet},
            {"NoVest", ClassRole::NoVest},       {"Vest", ClassRole::Vest},
            {"RegularHat", ClassRole::NoHelmet}, {"Person", ClassRole::Person}};
}

ClassMap defaultClassMap() {
    const Logger log{"CLASS_MAP", LogLevel::None};
    return makeClassMap(defaultClassSpecs(), log).value_or(ClassMap{});
}

std::optional<ClassMap> makeClassMap(const std::vector<ClassSpec>& specs, const Logger& log) {
    if (specs.empty() || specs.size() > maxClasses) {
        log.error("classes: ", specs.size(), " given, from 1 to ", maxClasses, " are accepted");
        return std::nullopt;
    }
    ClassMap map;
    for (std::size_t index{0}; index < specs.size(); ++index) {
        const ClassSpec& spec{specs[index]};
        if (!validName(spec.name)) {
            log.error("classes: the name of class ", index, " (\"", spec.name, "\") must be 1 to ",
                      maxClassNameChars, " characters: letters, digits, _ or -");
            return std::nullopt;
        }
        map.names.push_back(spec.name);
        const auto classId{static_cast<int>(index)};
        switch (spec.role) {
        case ClassRole::Person:
            if (map.person >= 0) {
                log.error("classes: the role person is given to more than one class");
                return std::nullopt;
            }
            map.person = classId;
            break;
        case ClassRole::Helmet:
            map.helmet.push_back(classId);
            break;
        case ClassRole::NoHelmet:
            map.noHelmet.push_back(classId);
            break;
        case ClassRole::Vest:
            map.vest.push_back(classId);
            break;
        case ClassRole::NoVest:
            map.noVest.push_back(classId);
            break;
        case ClassRole::None:
            break;
        }
    }
    // Without a helmet or vest class the head or the body of PartState has only its violation
    // classes: nothing votes against a wrong NoHelmet or NoVest box.
    const std::array<std::pair<bool, ClassRole>, 5> required{
        {{map.person >= 0, ClassRole::Person},
         {!map.helmet.empty(), ClassRole::Helmet},
         {!map.noHelmet.empty(), ClassRole::NoHelmet},
         {!map.vest.empty(), ClassRole::Vest},
         {!map.noVest.empty(), ClassRole::NoVest}}};
    for (const auto& [present, role] : required) {
        if (!present) {
            log.error("classes: no class has the role ", roleText(role));
            return std::nullopt;
        }
    }
    return map;
}
