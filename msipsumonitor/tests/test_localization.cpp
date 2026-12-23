// Every text is non-empty in both languages (also the older tables).
#include "Localization/Loc.h"
#include "test_check.h"

#include <cstring>

namespace
{
template <typename Id>
void CheckAll(Id count)
{
    for (std::size_t index = 0; index < static_cast<std::size_t>(count); ++index)
    {
        const char* text = Loc::Get().GetText(static_cast<Id>(index));
        CHECK(text != nullptr);
        CHECK(text[0] != '\0');
    }
}
} // namespace

int main()
{
    for (Language language : {Language::Polish, Language::English})
    {
        Loc::Get().SetLanguage(language);
        CHECK(Loc::Get().GetLanguage() == language);
        CheckAll(Main::TextId::Count);
        CheckAll(Information::TextId::Count);
        CheckAll(Telemetry::TextId::Count);
        CheckAll(Control::TextId::Count);
        CheckAll(Graph::TextId::Count);
        CheckAll(Settings::TextId::Count);
        CheckAll(Errors::TextId::Count);
        CheckAll(Ui::TextId::Count);
    }
    Loc::Get().SetLanguage(Language::Polish);
    CHECK(std::strcmp(TR(Ui::TextId::NavEvents), "Zdarzenia") == 0);
    Loc::Get().SetLanguage(Language::English);
    CHECK(std::strcmp(TR(Ui::TextId::NavEvents), "Events") == 0);
    return 0;
}
