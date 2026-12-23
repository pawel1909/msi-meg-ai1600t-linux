#pragma once

#include "imgui.h"

class PSU;


class ControlPanel
{
public:

    explicit ControlPanel(PSU& psu);

    void Draw(ImVec2 size);


private:

    PSU& psu;
};