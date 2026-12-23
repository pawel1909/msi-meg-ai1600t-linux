#pragma once

#include <string>

#include "imgui.h"



class ValueDisplay
{
private:
    std::string label;
    std::string unit;
    double value;
    int decimals;
public:
    ValueDisplay(
        const std::string& label,
        double value,
        const std::string& unit = "",
        int decimals = 1
    );

    void Draw();

    void SetValue(double value);

    [[nodiscard]] double GetValue() const;

    void SetLabel(const std::string& label);

    void SetUnit(const std::string& unit);
};
