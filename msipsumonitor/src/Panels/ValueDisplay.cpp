#include "ValueDisplay.h"

#include <cmath>
#include <cstdio>

ValueDisplay::ValueDisplay(
    const std::string& label,
    double value,
    const std::string& unit,
    int decimals
)
    :   label(label),
        unit(unit),
        value(value),
        decimals(decimals)
{
}
    

void ValueDisplay::Draw()
{
    // Etykieta
    ImGui::Text(
        "%s",
        label.c_str()
    );

    // Larger font
    ImGui::SetWindowFontScale(1.4f);

    if (!std::isfinite(value))
    {
        // Value with a quality flag (out of range or missing).
        if (unit.empty())
            ImGui::TextUnformatted("?");
        else
            ImGui::Text("? %s", unit.c_str());
    }
    else if (unit.empty())
    {
        ImGui::Text(
            "%.*f",
            decimals,
            value
        );
    
    }
    else
    {
        ImGui::Text(
            "%.*f %s",
            decimals,
            value,
            unit.c_str()
        );
    }

    // Powrot do starej czcionki
    ImGui::SetWindowFontScale(1.0f);
    
    
}


void ValueDisplay::SetValue(double value)
{
    this->value = value;
}

double ValueDisplay::GetValue() const
{
    return value;
}

void ValueDisplay::SetLabel(const std::string& label)
{
    this->label = label;
}

void ValueDisplay::SetUnit(const std::string& unit)
{
    this->unit = unit;
}
