#include "Loc.h"
// UI texts in Polish (PL) and English (EN); English is the default.

namespace
{

#pragma region MAIN
    // --- MAIN (PL) ---
    constexpr auto mainPL = []() constexpr
    {
        Loc::MainTable arr{};
        arr[static_cast<std::size_t>(Main::TextId::Title)] = "MSI MEG ai1600 Monitor";
        arr[static_cast<std::size_t>(Main::TextId::Button1)] = "Monitor";
        arr[static_cast<std::size_t>(Main::TextId::Button2)] = "Informacje";
        return arr;
    }();

    // --- MAIN (EN) ---
    constexpr auto mainEN = []() constexpr
    {
        Loc::MainTable arr{};
        arr[static_cast<std::size_t>(Main::TextId::Title)] = "MSI MEG ai1600 Monitor";
        arr[static_cast<std::size_t>(Main::TextId::Button1)] = "Monitor";
        arr[static_cast<std::size_t>(Main::TextId::Button2)] = "Information";
        return arr;
    }();
#pragma endregion MAIN

#pragma region TELEMETRY
    // --- TELEMETRY (PL) ---
    constexpr auto telPL = []() constexpr
    {
        Loc::TelemetryTable arr{};

        arr[static_cast<std::size_t>(Telemetry::TextId::Title)] =
            "TELEMETRIA";

        arr[static_cast<std::size_t>(Telemetry::TextId::Power)] =
            "Moc całkowita";

        arr[static_cast<std::size_t>(Telemetry::TextId::AveragePower)] =
            "Średnia — bieżąca minuta";

        arr[static_cast<std::size_t>(Telemetry::TextId::Efficiency)] =
            "Sprawność";

        arr[static_cast<std::size_t>(Telemetry::TextId::AverageEfficiency)] =
            "Śr. sprawność — bieżąca minuta";

        arr[static_cast<std::size_t>(Telemetry::TextId::Temperature)] =
            "Temperatura";

        arr[static_cast<std::size_t>(Telemetry::TextId::EnergyToday)] =
            "ENERGIA — DZISIAJ";

        arr[static_cast<std::size_t>(Telemetry::TextId::EstimatedInputEnergy)] =
            "Pobrana z sieci (szac.)";

        arr[static_cast<std::size_t>(Telemetry::TextId::ReportedEnergy)] =
            "Wyjściowa PSU";

        arr[static_cast<std::size_t>(Telemetry::TextId::EnergyCoverage)] =
            "Pokrycie danych: wejście %.1f%%, wyjście %.1f%%";

        arr[static_cast<std::size_t>(Telemetry::TextId::EnergyDate)] =
            "Dzień: %s (%s)";

        arr[static_cast<std::size_t>(Telemetry::TextId::EnergyUnavailable)] =
            "Dane energii są niedostępne.";

        arr[static_cast<std::size_t>(Telemetry::TextId::NoEnergyToday)] =
            "Brak poprawnych danych energii dla bieżącego dnia.";

        arr[static_cast<std::size_t>(Telemetry::TextId::InputEnergyUnavailable)] =
            "Nie można oszacować energii z sieci — brak poprawnych danych sprawności.";

        arr[static_cast<std::size_t>(Telemetry::TextId::TotalEnergy)] =
            "ENERGIA — ŁĄCZNIE";

        arr[static_cast<std::size_t>(Telemetry::TextId::TotalRecordedInputEnergy)] =
            "Zarejestrowana energia z sieci";

        arr[static_cast<std::size_t>(Telemetry::TextId::TotalEnergyUnavailable)] =
            "Łączny licznik energii jest niedostępny.";

        arr[static_cast<std::size_t>(Telemetry::TextId::TotalEnergyInfo)] =
            "Pomiar od: %s • poprawne dane wejściowe: %.1f h";

        arr[static_cast<std::size_t>(Telemetry::TextId::TotalInputUnavailable)] =
            "Brak poprawnych danych sprawności dla energii wejściowej.";

        arr[static_cast<std::size_t>(Telemetry::TextId::WeeklyEnergy)] =
            "ENERGIA — BIEŻĄCY TYDZIEŃ";

        arr[static_cast<std::size_t>(Telemetry::TextId::WeeklyEnergyAxis)] =
            "Energia [kWh]";

        arr[static_cast<std::size_t>(Telemetry::TextId::WeeklyEnergySeries)] =
            "Pobrana z sieci (szac.)";

        arr[static_cast<std::size_t>(Telemetry::TextId::WeeklyEnergyUnavailable)] =
            "Brak danych energii dla bieżącego tygodnia.";

        arr[static_cast<std::size_t>(Telemetry::TextId::WeeklyEnergyCoverage)] =
            "Pokrycie danych wejściowych: %.1f%%";

        arr[static_cast<std::size_t>(Telemetry::TextId::WeekCurrentDay)] =
            "Bieżący, niepełny dzień";

        arr[static_cast<std::size_t>(Telemetry::TextId::MondayShort)] = "Pon";
        arr[static_cast<std::size_t>(Telemetry::TextId::TuesdayShort)] = "Wt";
        arr[static_cast<std::size_t>(Telemetry::TextId::WednesdayShort)] = "Śr";
        arr[static_cast<std::size_t>(Telemetry::TextId::ThursdayShort)] = "Czw";
        arr[static_cast<std::size_t>(Telemetry::TextId::FridayShort)] = "Pt";
        arr[static_cast<std::size_t>(Telemetry::TextId::SaturdayShort)] = "Sob";
        arr[static_cast<std::size_t>(Telemetry::TextId::SundayShort)] = "Niedz";

        arr[static_cast<std::size_t>(Telemetry::TextId::Fan)] =
            "Wentylator";

        arr[static_cast<std::size_t>(Telemetry::TextId::Voltage)] =
            "Napięcie";

        arr[static_cast<std::size_t>(Telemetry::TextId::Current)] =
            "Prąd";

        // --- RAILS ---

        arr[static_cast<std::size_t>(Telemetry::TextId::PowerRails)] =
            "Szyny zasilające";

        arr[static_cast<std::size_t>(Telemetry::TextId::Rail12V)] =
            "12 V";

        arr[static_cast<std::size_t>(Telemetry::TextId::Rail5V)] =
            "5 V";

        arr[static_cast<std::size_t>(Telemetry::TextId::Rail3V3)] =
            "3,3 V";

        // --- CONNECTION STATUS ---

        arr[static_cast<std::size_t>(Telemetry::TextId::ApiUnavailable)] =
            "API niedostępne";

        arr[static_cast<std::size_t>(Telemetry::TextId::PsuDisconnected)] =
            "API działa, ale PSU jest odłączony";

        arr[static_cast<std::size_t>(Telemetry::TextId::StaleData)] =
            "Dane są nieaktualne (%lld s)";

        arr[static_cast<std::size_t>(Telemetry::TextId::Connected)] =
            "Połączono • próbka sprzed %lld s";

        arr[static_cast<std::size_t>(Telemetry::TextId::WaitingForSample)] =
            "Oczekiwanie na pierwszą poprawną próbkę telemetryczną.";

        arr[static_cast<std::size_t>(Telemetry::TextId::LastSample)] =
            "Ostatnia próbka: %s";

        arr[static_cast<std::size_t>(Telemetry::TextId::SampleFlagged)] =
            "Próbka oznaczona przez psud: wartości poza zakresem fizycznym pokazano jako ?";

        arr[static_cast<std::size_t>(Telemetry::TextId::SampleWarning)] =
            "Ostrzeżenie kontroli spójności (np. napięcie poza tolerancją ATX)";

        arr[static_cast<std::size_t>(Telemetry::TextId::NoCurrentMinuteSamples)] =
            "Brak próbek z bieżącej minuty";

        arr[static_cast<std::size_t>(Telemetry::TextId::MinuteAverageInfo)] =
            "Średnia z %zu próbek bieżącej minuty; "
            "wartość jest zerowana przy zmianie minuty.";

        // --- UNITS ---

        arr[static_cast<std::size_t>(Telemetry::TextId::UnitW)] =
            "W";

        arr[static_cast<std::size_t>(Telemetry::TextId::UnitPercent)] =
            "%";

        arr[static_cast<std::size_t>(Telemetry::TextId::UnitCelsius)] =
            "°C";

        arr[static_cast<std::size_t>(Telemetry::TextId::UnitRpm)] =
            "RPM";

        arr[static_cast<std::size_t>(Telemetry::TextId::UnitVolt)] =
            "V";

        arr[static_cast<std::size_t>(Telemetry::TextId::UnitAmpere)] =
            "A";

        arr[static_cast<std::size_t>(Telemetry::TextId::UnitKWh)] =
            "kWh";

        return arr;
    }();

    // --- TELEMETRY (EN) ---
    constexpr auto telEN = []() constexpr
    {
        Loc::TelemetryTable arr{};

        arr[static_cast<std::size_t>(Telemetry::TextId::Title)] =
            "TELEMETRY";

        arr[static_cast<std::size_t>(Telemetry::TextId::Power)] =
            "Total power";

        arr[static_cast<std::size_t>(Telemetry::TextId::AveragePower)] =
            "Average — current minute";

        arr[static_cast<std::size_t>(Telemetry::TextId::Efficiency)] =
            "Efficiency";

        arr[static_cast<std::size_t>(Telemetry::TextId::AverageEfficiency)] =
            "Avg. efficiency — current minute";

        arr[static_cast<std::size_t>(Telemetry::TextId::Temperature)] =
            "Temperature";

        arr[static_cast<std::size_t>(Telemetry::TextId::EnergyToday)] =
            "ENERGY — TODAY";

        arr[static_cast<std::size_t>(Telemetry::TextId::EstimatedInputEnergy)] =
            "Grid input (estimated)";

        arr[static_cast<std::size_t>(Telemetry::TextId::ReportedEnergy)] =
            "PSU output";

        arr[static_cast<std::size_t>(Telemetry::TextId::EnergyCoverage)] =
            "Data coverage: input %.1f%%, output %.1f%%";

        arr[static_cast<std::size_t>(Telemetry::TextId::EnergyDate)] =
            "Day: %s (%s)";

        arr[static_cast<std::size_t>(Telemetry::TextId::EnergyUnavailable)] =
            "Energy data is unavailable.";

        arr[static_cast<std::size_t>(Telemetry::TextId::NoEnergyToday)] =
            "No valid energy data for the current day.";

        arr[static_cast<std::size_t>(Telemetry::TextId::InputEnergyUnavailable)] =
            "Grid energy cannot be estimated because valid efficiency data is missing.";

        arr[static_cast<std::size_t>(Telemetry::TextId::TotalEnergy)] =
            "ENERGY — TOTAL";

        arr[static_cast<std::size_t>(Telemetry::TextId::TotalRecordedInputEnergy)] =
            "Recorded grid energy";

        arr[static_cast<std::size_t>(Telemetry::TextId::TotalEnergyUnavailable)] =
            "The cumulative energy counter is unavailable.";

        arr[static_cast<std::size_t>(Telemetry::TextId::TotalEnergyInfo)] =
            "Measured since: %s • valid input data: %.1f h";

        arr[static_cast<std::size_t>(Telemetry::TextId::TotalInputUnavailable)] =
            "No valid efficiency data is available for input energy.";

        arr[static_cast<std::size_t>(Telemetry::TextId::WeeklyEnergy)] =
            "ENERGY — CURRENT WEEK";

        arr[static_cast<std::size_t>(Telemetry::TextId::WeeklyEnergyAxis)] =
            "Energy [kWh]";

        arr[static_cast<std::size_t>(Telemetry::TextId::WeeklyEnergySeries)] =
            "Grid input (estimated)";

        arr[static_cast<std::size_t>(Telemetry::TextId::WeeklyEnergyUnavailable)] =
            "No energy data is available for the current week.";

        arr[static_cast<std::size_t>(Telemetry::TextId::WeeklyEnergyCoverage)] =
            "Input data coverage: %.1f%%";

        arr[static_cast<std::size_t>(Telemetry::TextId::WeekCurrentDay)] =
            "Current, incomplete day";

        arr[static_cast<std::size_t>(Telemetry::TextId::MondayShort)] = "Mon";
        arr[static_cast<std::size_t>(Telemetry::TextId::TuesdayShort)] = "Tue";
        arr[static_cast<std::size_t>(Telemetry::TextId::WednesdayShort)] = "Wed";
        arr[static_cast<std::size_t>(Telemetry::TextId::ThursdayShort)] = "Thu";
        arr[static_cast<std::size_t>(Telemetry::TextId::FridayShort)] = "Fri";
        arr[static_cast<std::size_t>(Telemetry::TextId::SaturdayShort)] = "Sat";
        arr[static_cast<std::size_t>(Telemetry::TextId::SundayShort)] = "Sun";

        arr[static_cast<std::size_t>(Telemetry::TextId::Fan)] =
            "Fan";

        arr[static_cast<std::size_t>(Telemetry::TextId::Voltage)] =
            "Voltage";

        arr[static_cast<std::size_t>(Telemetry::TextId::Current)] =
            "Current";

        // --- RAILS ---

        arr[static_cast<std::size_t>(Telemetry::TextId::PowerRails)] =
            "Power rails";

        arr[static_cast<std::size_t>(Telemetry::TextId::Rail12V)] =
            "12 V";

        arr[static_cast<std::size_t>(Telemetry::TextId::Rail5V)] =
            "5 V";

        arr[static_cast<std::size_t>(Telemetry::TextId::Rail3V3)] =
            "3.3 V";

        // --- CONNECTION STATUS ---

        arr[static_cast<std::size_t>(Telemetry::TextId::ApiUnavailable)] =
            "API unavailable";

        arr[static_cast<std::size_t>(Telemetry::TextId::PsuDisconnected)] =
            "API is available, but the PSU is disconnected";

        arr[static_cast<std::size_t>(Telemetry::TextId::StaleData)] =
            "Data is stale (%lld s)";

        arr[static_cast<std::size_t>(Telemetry::TextId::Connected)] =
            "Connected • sample from %lld s ago";

        arr[static_cast<std::size_t>(Telemetry::TextId::WaitingForSample)] =
            "Waiting for the first valid telemetry sample.";

        arr[static_cast<std::size_t>(Telemetry::TextId::LastSample)] =
            "Last sample: %s";

        arr[static_cast<std::size_t>(Telemetry::TextId::SampleFlagged)] =
            "Sample flagged by psud: values outside physical limits are shown as ?";

        arr[static_cast<std::size_t>(Telemetry::TextId::SampleWarning)] =
            "Consistency check warning (e.g. voltage outside ATX tolerance)";

        arr[static_cast<std::size_t>(Telemetry::TextId::NoCurrentMinuteSamples)] =
            "No samples from the current minute";

        arr[static_cast<std::size_t>(Telemetry::TextId::MinuteAverageInfo)] =
            "Average from %zu samples in the current minute; "
            "the value is reset when the minute changes.";

        // --- UNITS ---

        arr[static_cast<std::size_t>(Telemetry::TextId::UnitW)] =
            "W";

        arr[static_cast<std::size_t>(Telemetry::TextId::UnitPercent)] =
            "%";

        arr[static_cast<std::size_t>(Telemetry::TextId::UnitCelsius)] =
            "°C";

        arr[static_cast<std::size_t>(Telemetry::TextId::UnitRpm)] =
            "RPM";

        arr[static_cast<std::size_t>(Telemetry::TextId::UnitVolt)] =
            "V";

        arr[static_cast<std::size_t>(Telemetry::TextId::UnitAmpere)] =
            "A";

        arr[static_cast<std::size_t>(Telemetry::TextId::UnitKWh)] =
            "kWh";

        return arr;
    }();
#pragma endregion TELEMETRY

#pragma region INFORMATION

    // --- INFORMATION (PL) ---
    constexpr auto informationPL = []() constexpr
    {
        Loc::InformationTable arr{};

        arr[static_cast<std::size_t>(
            Information::TextId::Title)] =
            "MSI PSU Monitor";

        arr[static_cast<std::size_t>(
            Information::TextId::Description)] =
            "Aplikacja odczytuje lokalne API psud w osobnym wątku. "
            "Nie otwiera urządzenia USB ani bazy SQLite, dzięki czemu "
            "nie zakłóca pracy daemona.";

        arr[static_cast<std::size_t>(
            Information::TextId::LatestRefresh)] =
            "Najnowsza telemetria: odświeżanie co 1 sekundę";

        arr[static_cast<std::size_t>(
            Information::TextId::HistoryCapacity)] =
            "Historia: maksymalnie 3600 próbek w RAM";

        arr[static_cast<std::size_t>(
            Information::TextId::HistorySynchronization)] =
            "Synchronizacja historii z bazą: co 60 sekund";

        arr[static_cast<std::size_t>(
            Information::TextId::ReadOnlyApi)] =
            "API tylko do odczytu; brak sterowania wentylatorem";

        arr[static_cast<std::size_t>(
            Information::TextId::Documentation)] =
            "Pełny opis: docs/API_INTEGRATION.md";

        return arr;
    }();

    // --- INFORMATION (EN) ---
    constexpr auto informationEN = []() constexpr
    {
        Loc::InformationTable arr{};

        arr[static_cast<std::size_t>(
            Information::TextId::Title)] =
            "MSI PSU Monitor";

        arr[static_cast<std::size_t>(
            Information::TextId::Description)] =
            "The application reads the local psud API in a separate thread. "
            "It does not open the USB device or the SQLite database, so it "
            "does not interfere with the daemon.";

        arr[static_cast<std::size_t>(
            Information::TextId::LatestRefresh)] =
            "Latest telemetry: refreshed every 1 second";

        arr[static_cast<std::size_t>(
            Information::TextId::HistoryCapacity)] =
            "History: up to 3600 samples stored in RAM";

        arr[static_cast<std::size_t>(
            Information::TextId::HistorySynchronization)] =
            "History synchronization with the database: every 60 seconds";

        arr[static_cast<std::size_t>(
            Information::TextId::ReadOnlyApi)] =
            "Read-only API; fan control is not available";

        arr[static_cast<std::size_t>(
            Information::TextId::Documentation)] =
            "Full documentation: docs/API_INTEGRATION.md";

        return arr;
    }();

#pragma endregion INFORMATION

#pragma region CONTROL

    // --- CONTROL (PL) ---
    constexpr auto controlPL = []() constexpr
    {
        Loc::ControlTable arr{};

        arr[static_cast<std::size_t>(Control::TextId::ApiConnection)] =
            "POŁĄCZENIE API";

        arr[static_cast<std::size_t>(Control::TextId::Address)] =
            "Adres";

        arr[static_cast<std::size_t>(Control::TextId::DaemonAvailable)] =
            "Daemon dostępny";

        arr[static_cast<std::size_t>(Control::TextId::DaemonUnavailable)] =
            "Daemon niedostępny";

        arr[static_cast<std::size_t>(Control::TextId::RefreshHistory)] =
            "Odśwież telemetrię i energię";

        arr[static_cast<std::size_t>(Control::TextId::Security)] =
            "Bezpieczeństwo";

        arr[static_cast<std::size_t>(Control::TextId::SecurityDescription)] =
            "Klient tylko odczytuje dane; jedyny zapis to start i stop sesji. Sterowanie wentylatorem nie jest "
            "udostępnione, ponieważ psud nie ma bezpiecznego endpointu sterującego.";

        arr[static_cast<std::size_t>(Control::TextId::SecurityWarning)] =
            "Nie wystawiaj portu 9187 poza 127.0.0.1 bez uwierzytelnionego proxy TLS.";

        return arr;
    }();

    // --- CONTROL (EN) ---
    constexpr auto controlEN = []() constexpr
    {
        Loc::ControlTable arr{};

        arr[static_cast<std::size_t>(Control::TextId::ApiConnection)] =
            "API CONNECTION";

        arr[static_cast<std::size_t>(Control::TextId::Address)] =
            "Address";

        arr[static_cast<std::size_t>(Control::TextId::DaemonAvailable)] =
            "Daemon available";

        arr[static_cast<std::size_t>(Control::TextId::DaemonUnavailable)] =
            "Daemon unavailable";

        arr[static_cast<std::size_t>(Control::TextId::RefreshHistory)] =
            "Refresh telemetry and energy";

        arr[static_cast<std::size_t>(Control::TextId::Security)] =
            "Security";

        arr[static_cast<std::size_t>(Control::TextId::SecurityDescription)] =
            "The client only reads data; the one write is starting or stopping a session. Fan control is not available "
            "because psud does not provide a secure control endpoint.";

        arr[static_cast<std::size_t>(Control::TextId::SecurityWarning)] =
            "Do not expose port 9187 outside 127.0.0.1 without an authenticated TLS proxy.";

        return arr;
    }();

#pragma endregion CONTROL

#pragma region GRAPH

    // --- GRAPH (PL) ---
    constexpr auto graphPL = []() constexpr
    {
        Loc::GraphTable arr{};

        arr[static_cast<std::size_t>(Graph::TextId::Title)] =
            "HISTORIA TELEMETRII";

        arr[static_cast<std::size_t>(Graph::TextId::SamplesInMemory)] =
            "(%zu próbek w pamięci)";

        arr[static_cast<std::size_t>(Graph::TextId::FollowLatest)] =
            "Śledź najnowsze dane";

        arr[static_cast<std::size_t>(Graph::TextId::Range)] =
            "Zakres";

        arr[static_cast<std::size_t>(Graph::TextId::Range1Minute)] =
            "1 min";

        arr[static_cast<std::size_t>(Graph::TextId::Range5Minutes)] =
            "5 min";

        arr[static_cast<std::size_t>(Graph::TextId::Range15Minutes)] =
            "15 min";

        arr[static_cast<std::size_t>(Graph::TextId::Range30Minutes)] =
            "30 min";

        arr[static_cast<std::size_t>(Graph::TextId::Range1Hour)] =
            "1 h";

        arr[static_cast<std::size_t>(Graph::TextId::Range6Hours)] =
            "6 h";

        arr[static_cast<std::size_t>(Graph::TextId::Range24Hours)] =
            "24 h";

        arr[static_cast<std::size_t>(Graph::TextId::Range7Days)] =
            "7 dni";

        arr[static_cast<std::size_t>(Graph::TextId::Range30Days)] =
            "30 dni";

        arr[static_cast<std::size_t>(Graph::TextId::AggregateInfo)] =
            "agregaty %s, przedział %s, %zu punktów";

        arr[static_cast<std::size_t>(Graph::TextId::AggregateIncomplete)] =
            "(psud jeszcze uzupełnia agregaty starszych danych)";

        arr[static_cast<std::size_t>(Graph::TextId::AggregateLoading)] =
            "Wczytywanie historii z psud...";

        arr[static_cast<std::size_t>(Graph::TextId::AggregateUnavailable)] =
            "Długie zakresy wymagają psud 1.5.0 lub nowszego. Błąd: %s";

        arr[static_cast<std::size_t>(Graph::TextId::AggregateEmpty)] =
            "Brak zapisanych danych w tym zakresie.";

        arr[static_cast<std::size_t>(Graph::TextId::MinMaxBand)] =
            "min–maks";

        arr[static_cast<std::size_t>(Graph::TextId::Average)] =
            "średnia";

        arr[static_cast<std::size_t>(Graph::TextId::EmptyHistory)] =
            "Historia jest pusta. Poczekaj na próbki albo sprawdź połączenie z psud.";

        arr[static_cast<std::size_t>(Graph::TextId::SkippedRecords)] =
            "pominięto %zu uszkodzonych rekordów";

        arr[static_cast<std::size_t>(Graph::TextId::FlaggedSamples)] =
            "(%zu próbek z flagą jakości)";

        arr[static_cast<std::size_t>(Graph::TextId::Time)] =
            "Czas";

        arr[static_cast<std::size_t>(Graph::TextId::Power)] =
            "Moc";

        arr[static_cast<std::size_t>(Graph::TextId::PowerAxis)] =
            "Moc [W]";

        arr[static_cast<std::size_t>(Graph::TextId::Temperature)] =
            "Temperatura";

        arr[static_cast<std::size_t>(Graph::TextId::TemperatureAxis)] =
            "Temperatura [°C]";

        arr[static_cast<std::size_t>(Graph::TextId::Efficiency)] =
            "Sprawność";

        arr[static_cast<std::size_t>(Graph::TextId::EfficiencyAxis)] =
            "Sprawność [%]";

        arr[static_cast<std::size_t>(Graph::TextId::Fan)] =
            "Wentylator";

        arr[static_cast<std::size_t>(Graph::TextId::FanAxis)] =
            "Prędkość [RPM]";

        arr[static_cast<std::size_t>(Graph::TextId::Voltages)] =
            "Napięcia";

        arr[static_cast<std::size_t>(Graph::TextId::VoltageAxis)] =
            "Napięcie [V]";

        arr[static_cast<std::size_t>(Graph::TextId::Rail12V)] =
            "12 V";

        arr[static_cast<std::size_t>(Graph::TextId::Rail5V)] =
            "5 V";

        arr[static_cast<std::size_t>(Graph::TextId::Rail3V3)] =
            "3,3 V";

        return arr;
    }();

    // --- GRAPH (EN) ---
    constexpr auto graphEN = []() constexpr
    {
        Loc::GraphTable arr{};

        arr[static_cast<std::size_t>(Graph::TextId::Title)] =
            "TELEMETRY HISTORY";

        arr[static_cast<std::size_t>(Graph::TextId::SamplesInMemory)] =
            "(%zu samples in memory)";

        arr[static_cast<std::size_t>(Graph::TextId::FollowLatest)] =
            "Follow latest data";

        arr[static_cast<std::size_t>(Graph::TextId::Range)] =
            "Range";

        arr[static_cast<std::size_t>(Graph::TextId::Range1Minute)] =
            "1 min";

        arr[static_cast<std::size_t>(Graph::TextId::Range5Minutes)] =
            "5 min";

        arr[static_cast<std::size_t>(Graph::TextId::Range15Minutes)] =
            "15 min";

        arr[static_cast<std::size_t>(Graph::TextId::Range30Minutes)] =
            "30 min";

        arr[static_cast<std::size_t>(Graph::TextId::Range1Hour)] =
            "1 h";

        arr[static_cast<std::size_t>(Graph::TextId::Range6Hours)] =
            "6 h";

        arr[static_cast<std::size_t>(Graph::TextId::Range24Hours)] =
            "24 h";

        arr[static_cast<std::size_t>(Graph::TextId::Range7Days)] =
            "7 days";

        arr[static_cast<std::size_t>(Graph::TextId::Range30Days)] =
            "30 days";

        arr[static_cast<std::size_t>(Graph::TextId::AggregateInfo)] =
            "aggregates %s, bucket %s, %zu points";

        arr[static_cast<std::size_t>(Graph::TextId::AggregateIncomplete)] =
            "(psud is still building aggregates for older data)";

        arr[static_cast<std::size_t>(Graph::TextId::AggregateLoading)] =
            "Loading history from psud...";

        arr[static_cast<std::size_t>(Graph::TextId::AggregateUnavailable)] =
            "Long ranges require psud 1.5.0 or newer. Error: %s";

        arr[static_cast<std::size_t>(Graph::TextId::AggregateEmpty)] =
            "No stored data in this range.";

        arr[static_cast<std::size_t>(Graph::TextId::MinMaxBand)] =
            "min–max";

        arr[static_cast<std::size_t>(Graph::TextId::Average)] =
            "average";

        arr[static_cast<std::size_t>(Graph::TextId::EmptyHistory)] =
            "History is empty. Wait for samples or check the connection to psud.";

        arr[static_cast<std::size_t>(Graph::TextId::SkippedRecords)] =
            "%zu invalid records skipped";

        arr[static_cast<std::size_t>(Graph::TextId::FlaggedSamples)] =
            "(%zu samples with quality flag)";

        arr[static_cast<std::size_t>(Graph::TextId::Time)] =
            "Time";

        arr[static_cast<std::size_t>(Graph::TextId::Power)] =
            "Power";

        arr[static_cast<std::size_t>(Graph::TextId::PowerAxis)] =
            "Power [W]";

        arr[static_cast<std::size_t>(Graph::TextId::Temperature)] =
            "Temperature";

        arr[static_cast<std::size_t>(Graph::TextId::TemperatureAxis)] =
            "Temperature [°C]";

        arr[static_cast<std::size_t>(Graph::TextId::Efficiency)] =
            "Efficiency";

        arr[static_cast<std::size_t>(Graph::TextId::EfficiencyAxis)] =
            "Efficiency [%]";

        arr[static_cast<std::size_t>(Graph::TextId::Fan)] =
            "Fan";

        arr[static_cast<std::size_t>(Graph::TextId::FanAxis)] =
            "Speed [RPM]";

        arr[static_cast<std::size_t>(Graph::TextId::Voltages)] =
            "Voltages";

        arr[static_cast<std::size_t>(Graph::TextId::VoltageAxis)] =
            "Voltage [V]";

        arr[static_cast<std::size_t>(Graph::TextId::Rail12V)] =
            "12 V";

        arr[static_cast<std::size_t>(Graph::TextId::Rail5V)] =
            "5 V";

        arr[static_cast<std::size_t>(Graph::TextId::Rail3V3)] =
            "3.3 V";

        return arr;
    }();

#pragma endregion GRAPH

#pragma region SETTINGS
    // --- SETTINGS (PL) ---
    constexpr auto setPL = []() constexpr
    {
        Loc::SettingsTable arr{};
        arr[static_cast<std::size_t>(Settings::TextId::Language)] = "Język";
        arr[static_cast<std::size_t>(Settings::TextId::Title)] = "USTAWIENIA";
        arr[static_cast<std::size_t>(Settings::TextId::Theme)] = "Motyw";
        return arr;
    }();

    // --- SETTINGS (EN) ---
    constexpr auto setEN = []() constexpr
    {
        Loc::SettingsTable arr{};
        arr[static_cast<std::size_t>(Settings::TextId::Title)] = "SETTINGS";
        arr[static_cast<std::size_t>(Settings::TextId::Language)] = "Language";
        arr[static_cast<std::size_t>(Settings::TextId::Theme)] = "Theme";
        return arr;
    }();
#pragma endregion SETTINGS

#pragma region ERRORS
    // --- ERRORS (PL) ---
    constexpr auto errPL = []() constexpr
    {
        Loc::ErrorsTable arr{};

        arr[static_cast<std::size_t>(Errors::TextId::Title)] = "Wystąpił błąd";
        arr[static_cast<std::size_t>(Errors::TextId::GLFW)] = "Nie można uruchomić GLFW.\n";
        arr[static_cast<std::size_t>(Errors::TextId::Window)] = "Nie można utworzyć okna.\n";

        arr[static_cast<std::size_t>(Errors::TextId::PSU_NotJSON)] =
            "Odpowiedź nie ma typu application/json.\n";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_InvalidJSON)] =
            "Nieprawidłowy JSON: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_HTTPStatus)] =
            "Błąd HTTP: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingNumericField)] =
            "Brak pola liczbowego: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingBooleanField)] =
            "Brak pola logicznego: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingStringField)] =
            "Brak pola tekstowego: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingIntegerField)] =
            "Brak pola całkowitego: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_ValueOutOfRange)] =
            "Wartość poza zakresem: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingTimestamp)] =
            "Brak pola timestamp_utc";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_InvalidTimestamp)] =
            "Nieprawidłowy timestamp_utc";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingRail)] =
            "Brak szyny: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_TelemetryNotObject)] =
            "Pole telemetry nie jest obiektem";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingRailsObject)] =
            "Brak obiektu rails";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_HistoryRecordNotObject)] =
            "Rekord historii nie jest obiektem";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingConnectedField)] =
            "Brak pola connected";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_ConnectedWithoutTelemetry)] =
            "connected=true, ale brak danych telemetry";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingTelemetryArray)] =
            "Brak tablicy telemetry";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_EnergyDayNotObject)] =
            "Rekord energii nie jest obiektem";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingEnergyObject)] =
            "Brak obiektu energy";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingEnergyDaysArray)] =
            "Brak tablicy days historii energii";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_InvalidApiAddress)] =
            "Nieprawidłowy adres API";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_CurlInitFailed)] =
            "Nie można zainicjalizować libcurl";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_HttpClientCreateFailed)] =
            "Nie można utworzyć klienta HTTP";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_HistoryPrefix)] =
            "Historia: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_LatestTelemetryPrefix)] =
            "Najnowsza telemetria: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_EnergyTodayPrefix)] =
            "Energia dzisiejsza: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_EnergyHistoryPrefix)] =
            "Historia energii: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_EnergyTotalPrefix)] =
            "Energia łączna: ";

        return arr;
    }();

    // --- ERRORS (EN) ---
    constexpr auto errEN = []() constexpr
    {
        Loc::ErrorsTable arr{};

        arr[static_cast<std::size_t>(Errors::TextId::Title)] = "An error occurred";
        arr[static_cast<std::size_t>(Errors::TextId::GLFW)] = "GLFW cannot be started.\n";
        arr[static_cast<std::size_t>(Errors::TextId::Window)] = "Window cannot be created.\n";

        arr[static_cast<std::size_t>(Errors::TextId::PSU_NotJSON)] =
            "Response content type is not application/json.\n";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_InvalidJSON)] =
            "Invalid JSON: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_HTTPStatus)] =
            "HTTP error: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingNumericField)] =
            "Missing numeric field: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingBooleanField)] =
            "Missing boolean field: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingStringField)] =
            "Missing string field: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingIntegerField)] =
            "Missing integer field: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_ValueOutOfRange)] =
            "Value out of range: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingTimestamp)] =
            "Missing timestamp_utc field";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_InvalidTimestamp)] =
            "Invalid timestamp_utc";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingRail)] =
            "Missing rail: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_TelemetryNotObject)] =
            "Telemetry field is not an object";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingRailsObject)] =
            "Missing rails object";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_HistoryRecordNotObject)] =
            "History record is not an object";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingConnectedField)] =
            "Missing connected field";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_ConnectedWithoutTelemetry)] =
            "connected=true, but telemetry data is missing";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingTelemetryArray)] =
            "Missing telemetry array";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_EnergyDayNotObject)] =
            "Energy day record is not an object";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingEnergyObject)] =
            "Missing energy object";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_MissingEnergyDaysArray)] =
            "Missing energy history days array";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_InvalidApiAddress)] =
            "Invalid API address";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_CurlInitFailed)] =
            "Could not initialize libcurl";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_HttpClientCreateFailed)] =
            "Could not create HTTP client";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_HistoryPrefix)] =
            "History: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_LatestTelemetryPrefix)] =
            "Latest telemetry: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_EnergyTodayPrefix)] =
            "Today's energy: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_EnergyHistoryPrefix)] =
            "Energy history: ";
        arr[static_cast<std::size_t>(Errors::TextId::PSU_EnergyTotalPrefix)] =
            "Total energy: ";

        return arr;
    }();
#pragma endregion ERRORS

#pragma region UI
    // --- UI (PL/EN from UiStrings.inc) ---
    constexpr Loc::UiTable uiPL{{
#define UI_TEXT(id, pl, en) pl,
#include "UiStrings.inc"
#undef UI_TEXT
    }};

    constexpr Loc::UiTable uiEN{{
#define UI_TEXT(id, pl, en) en,
#include "UiStrings.inc"
#undef UI_TEXT
    }};
#pragma endregion UI
}

Loc::Loc()
{
    SetLanguage(Language::English);
}

Loc &Loc::Get()
{
    static Loc instance;
    return instance;
}

void Loc::SetLanguage(Language lang)
{
    language = lang;
    if (lang == Language::English)
    {
        currentMain        = &mainEN;
        currentInformation = &informationEN;
        currentTelemetry   = &telEN;
        currentControl     = &controlEN;
        currentGraph       = &graphEN;
        currentSettings    = &setEN;
        currentErrors      = &errEN;
        currentUi          = &uiEN;
    }
    else if (lang == Language::Polish)
    {
        currentMain        = &mainPL;
        currentInformation = &informationPL;
        currentTelemetry   = &telPL;
        currentControl     = &controlPL;
        currentGraph       = &graphPL;
        currentSettings    = &setPL;
        currentErrors      = &errPL;
        currentUi          = &uiPL;
    }
}
