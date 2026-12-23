#pragma once

// About view - versions, PSU model, licenses.

struct AppContext;

class AboutView
{
public:
    explicit AboutView(AppContext& context) : context_(context) {}
    void Draw();

private:
    AppContext& context_;
};
