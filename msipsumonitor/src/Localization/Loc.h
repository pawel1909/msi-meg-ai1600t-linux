#pragma once
#include "TextId.h"
#include <array>
#include <cstddef>

enum class Language {
    Polish,
    English
};

class Loc {
public:
    static Loc& Get();

    void SetLanguage(Language lang);
    [[nodiscard]] Language GetLanguage() const noexcept { return language; }

    // C++20: noexcept and [[nodiscard]] allow optimisation and prevent ignoring the result

    [[nodiscard]] constexpr const char* GetText(Main::TextId id) const noexcept {
        return (*currentMain)[static_cast<std::size_t>(id)];
    }

    [[nodiscard]] constexpr const char* GetText(Information::TextId id) const noexcept {
        return (*currentInformation)[static_cast<std::size_t>(id)];
    }

    [[nodiscard]] constexpr const char* GetText(Telemetry::TextId id) const noexcept {
        return (*currentTelemetry)[static_cast<std::size_t>(id)];
    }

    [[nodiscard]] constexpr const char* GetText(Control::TextId id) const noexcept {
        return (*currentControl)[static_cast<std::size_t>(id)];
    }

    [[nodiscard]] constexpr const char* GetText(Settings::TextId id) const noexcept {
        return (*currentSettings)[static_cast<std::size_t>(id)];
    }

    [[nodiscard]] constexpr const char* GetText(Errors::TextId id) const noexcept {
        return (*currentErrors)[static_cast<std::size_t>(id)];
    }

    [[nodiscard]] constexpr const char* GetText(Graph::TextId id) const noexcept{
        return (*currentGraph)[static_cast<std::size_t>(id)];
    }

    [[nodiscard]] constexpr const char* GetText(Ui::TextId id) const noexcept {
        return (*currentUi)[static_cast<std::size_t>(id)];
    }


    

    // Safe constant array types
    using MainTable = std::array<const char*, static_cast<std::size_t>(Main::TextId::Count)>;
    using InformationTable = std::array<const char*, static_cast<std::size_t>(Information::TextId::Count)>;
    using TelemetryTable = std::array<const char*, static_cast<std::size_t>(Telemetry::TextId::Count)>;
    using ControlTable = std::array<const char*, static_cast<std::size_t>(Control::TextId::Count)>;
    using GraphTable = std::array<const char*, static_cast<std::size_t>(Graph::TextId::Count)>;
    using SettingsTable  = std::array<const char*, static_cast<std::size_t>(Settings::TextId::Count)>;
    using ErrorsTable  = std::array<const char*, static_cast<std::size_t>(Errors::TextId::Count)>;
    using UiTable = std::array<const char*, static_cast<std::size_t>(Ui::TextId::Count)>;
    
    

private:
    Loc();


    const MainTable* currentMain = nullptr;
    const InformationTable* currentInformation = nullptr;
    const TelemetryTable* currentTelemetry = nullptr;
    const ControlTable* currentControl = nullptr;
    const GraphTable* currentGraph = nullptr;
    const SettingsTable*  currentSettings  = nullptr;
    const ErrorsTable*  currentErrors  = nullptr;
    const UiTable* currentUi = nullptr;
    Language language = Language::English;
};

#define TR(id) Loc::Get().GetText(id)