#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <GLFW/glfw3.h>

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

// Font with Latin Extended glyphs (the optional Polish UI needs them)
#include "Assets/Fonts/roboto.h"

#include "implot.h"

#include "Core/ApiClient.h"
#include "Core/AppContext.h"
#include "Core/Launch.h"
#include "Core/PngWriter.h"
#include "Core/Settings.h"
#include "Core/SingleInstance.h"
#include "Panels/MainWindow.h"
#include "PSU.h"
#include "Theme/Theme.h"

// Localization
#include "Localization/Loc.h"

#ifndef MSIPSU_VERSION
#define MSIPSU_VERSION "2.2.0-dev"
#endif

namespace
{
struct Options
{
    const char* view = nullptr;
    float scale = 0.0F;              // > 0: scale for this session only
    const char* language = nullptr;
    const char* theme = nullptr;
    const char* screenshot = nullptr;
    const char* tab = nullptr;
    bool selectEvent = false;
    bool selectSession = false;
    bool sessionCompare = false;
    double screenshotDelay = 4.0;
    // Desktop integration.
    bool minimized = false;          // start zminimalizowany (autostart)
    bool newInstance = false;        // without single-instance (tests, debugging)
    std::string urlView;             // widok z msipsumonitor:// view from msipsumonitor://view/<name>
    int width = 1280;
    int height = 720;
};

void PrintUsage()
{
    std::printf(
        "Usage: msipsumonitor [options]\n"
        "  --view NAME          start view: overview, analytics, events, sessions,\n"
        "                       diagnostics, settings, about\n"
        "  --scale X            UI scale for this session (0.75-3.0)\n"
        "  --lang pl|en         language for this session\n"
        "  --theme dark|light   theme for this session\n"
        "  --size WxH           initial window size (default 1280x720)\n"
        "  --tab NAME           Analytics tab: trend, load-profile, thermal,\n"
        "                       efficiency, rails, dynamics, compare\n"
        "  --select-event       select the newest event in the Events view\n"
        "  --select-session [compare]\n"
        "                       select the newest session (and compare the two\n"
        "                       newest) in the Sessions view\n"
        "  --screenshot FILE    save a PNG of the window after --screenshot-delay\n"
        "                       seconds and exit (visual tests)\n"
        "  --screenshot-delay S default 4\n"
        "  --minimized          start minimized (used by the login autostart)\n"
        "  --new-instance       do not hand over to an already running window\n"
        "  msipsumonitor://launch | msipsumonitor://view/NAME\n"
        "                       URL from the Plasma widget or the .desktop file;\n"
        "                       a running window is shown instead of a second one\n"
        "  --version            print version and exit\n"
        "Settings file: %s\n"
        "Environment: PSU_API_URL overrides the API address.\n",
        DefaultSettingsPath().c_str());
}

bool ParseOptions(int argc, char** argv, Options& options)
{
    for (int index = 1; index < argc; ++index)
    {
        const std::string argument = argv[index];
        const auto value = [&]() -> const char* {
            if (index + 1 >= argc)
            {
                std::fprintf(stderr, "%s: missing value\n", argument.c_str());
                std::exit(2);
            }
            return argv[++index];
        };
        if (argument == "--help" || argument == "-h")
        {
            PrintUsage();
            std::exit(0);
        }
        else if (argument == "--version")
        {
            std::printf("msipsumonitor %s\n", MSIPSU_VERSION);
            std::exit(0);
        }
        else if (argument == "--view")
            options.view = value();
        else if (argument == "--scale")
        {
            options.scale = std::strtof(value(), nullptr);
            if (!(options.scale >= MinimumScale && options.scale <= MaximumScale))
            {
                std::fprintf(stderr, "--scale must be 0.75-3.0\n");
                return false;
            }
        }
        else if (argument == "--lang")
            options.language = value();
        else if (argument == "--theme")
            options.theme = value();
        else if (argument == "--tab")
            options.tab = value();
        else if (argument == "--select-event")
            options.selectEvent = true;
        else if (argument == "--select-session")
        {
            options.selectSession = true;
            if (index + 1 < argc && std::strcmp(argv[index + 1], "compare") == 0)
            {
                options.sessionCompare = true;
                ++index;
            }
        }
        else if (argument == "--screenshot")
            options.screenshot = value();
        else if (argument == "--screenshot-delay")
            options.screenshotDelay = std::strtod(value(), nullptr);
        else if (argument == "--minimized")
            options.minimized = true;
        else if (argument == "--new-instance")
            options.newInstance = true;
        else if (IsLaunchUrl(argument))
        {
            // URL from the widget / .desktop file (Exec=msipsumonitor %u).
            // Up to 2.1.0 it was treated as an unknown option and ended the program.
            const LaunchRequest request = ParseLaunchUrl(argument);
            if (!request.warning.empty())
                std::fprintf(stderr, "%s\n", request.warning.c_str());
            if (!request.view.empty())
                options.urlView = request.view;
        }
        else if (argument == "--size")
        {
            if (std::sscanf(value(), "%dx%d", &options.width, &options.height) != 2 ||
                options.width < 320 || options.height < 240)
            {
                std::fprintf(stderr, "--size must be WxH\n");
                return false;
            }
        }
        else
        {
            std::fprintf(stderr, "unknown option: %s\n", argument.c_str());
            PrintUsage();
            return false;
        }
    }
    return true;
}

// UI scale: on Wayland GLFW scales the framebuffer (window coordinates are
// logical), so the UI stays 1:1 and ImGui rasterises the font at framebuffer
// density. On X11 framebuffer = window, so the UI is scaled by content scale.
float ComputeAutoScale(GLFWwindow* window, float& monitorScale)
{
    float scaleX = 1.0F;
    float scaleY = 1.0F;
    glfwGetWindowContentScale(window, &scaleX, &scaleY);
    monitorScale = scaleX > 0.0F ? scaleX : 1.0F;
    int windowWidth = 0;
    int windowHeight = 0;
    int framebufferWidth = 0;
    int framebufferHeight = 0;
    glfwGetWindowSize(window, &windowWidth, &windowHeight);
    glfwGetFramebufferSize(window, &framebufferWidth, &framebufferHeight);
    const float framebufferScale = windowWidth > 0 && framebufferWidth > 0
                                       ? static_cast<float>(framebufferWidth) / static_cast<float>(windowWidth)
                                       : 1.0F;
    return std::clamp(monitorScale / std::max(framebufferScale, 1.0F), MinimumScale, MaximumScale);
}

bool contentScaleChanged = false;
// User input since the last frame (GLFW callbacks set before the
// ImGui backend; the backend chains to them).
bool inputSeen = false;

void OnCursor(GLFWwindow*, double, double) { inputSeen = true; }
void OnMouseButton(GLFWwindow*, int, int, int) { inputSeen = true; }
void OnScroll(GLFWwindow*, double, double) { inputSeen = true; }
void OnKey(GLFWwindow*, int, int, int, int) { inputSeen = true; }
void OnChar(GLFWwindow*, unsigned int) { inputSeen = true; }
void OnFocus(GLFWwindow*, int) { inputSeen = true; }
void OnSize(GLFWwindow*, int, int) { inputSeen = true; }

void OnContentScale(GLFWwindow*, float, float)
{
    contentScaleChanged = true;
}

// Restores the window when a second instance asks. On Wayland KDE may
// only highlight the window in the task bar instead of raising it
// (focus stealing prevention).
void RaiseWindow(GLFWwindow* window)
{
    if (glfwGetWindowAttrib(window, GLFW_ICONIFIED) == GLFW_TRUE)
        glfwRestoreWindow(window);
    glfwShowWindow(window);
    glfwFocusWindow(window);
    glfwRequestWindowAttention(window);
}

// Captures a rectangle (logical window pixels) from the current framebuffer.
bool CaptureRect(GLFWwindow* window, ImVec2 minimum, ImVec2 maximum, const std::string& path,
                 std::string& error)
{
    int windowWidth = 0;
    int windowHeight = 0;
    int framebufferWidth = 0;
    int framebufferHeight = 0;
    glfwGetWindowSize(window, &windowWidth, &windowHeight);
    glfwGetFramebufferSize(window, &framebufferWidth, &framebufferHeight);
    if (windowWidth <= 0 || windowHeight <= 0)
    {
        error = "window has no size";
        return false;
    }
    const float sx = static_cast<float>(framebufferWidth) / static_cast<float>(windowWidth);
    const float sy = static_cast<float>(framebufferHeight) / static_cast<float>(windowHeight);
    const int x0 = std::clamp(static_cast<int>(std::floor(minimum.x * sx)), 0, framebufferWidth);
    const int x1 = std::clamp(static_cast<int>(std::ceil(maximum.x * sx)), 0, framebufferWidth);
    const int y0 = std::clamp(static_cast<int>(std::floor(minimum.y * sy)), 0, framebufferHeight);
    const int y1 = std::clamp(static_cast<int>(std::ceil(maximum.y * sy)), 0, framebufferHeight);
    const int width = x1 - x0;
    const int height = y1 - y0;
    if (width <= 0 || height <= 0)
    {
        error = "empty capture area";
        return false;
    }
    std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(GL_BACK);
    glReadPixels(x0, framebufferHeight - y1, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    // The framebuffer alpha channel may be transparent - the image must be opaque.
    for (std::size_t index = 3; index < pixels.size(); index += 4)
        pixels[index] = 255U;
    return Png::Write(path, width, height, pixels.data(), true, error);
}
} // namespace


int main(int argc, char** argv)
{
    Options options;
    if (!ParseOptions(argc, argv, options))
        return 2;

    // -------------------------------------------------
    // Single instance
    // -------------------------------------------------

    const std::string requestedView = options.view != nullptr ? std::string(options.view) : options.urlView;
    std::unique_ptr<SingleInstance> instance;
    if (!options.newInstance && options.screenshot == nullptr)
    {
        instance = std::make_unique<SingleInstance>();
        std::string instanceError;
        // Autostart when the window is already running: change nothing.
        const std::string message = options.minimized && requestedView.empty() ? std::string()
                                                                              : LaunchMessage(requestedView);
        switch (instance->Acquire(message, instanceError))
        {
        case SingleInstance::Role::Secondary:
            std::printf("MsiPsuMonitor is already running%s\n",
                        message.empty() ? "" : "; its window was asked to show");
            return 0;
        case SingleInstance::Role::Disabled:
            std::fprintf(stderr, "single instance disabled: %s\n", instanceError.c_str());
            instance.reset();
            break;
        case SingleInstance::Role::Primary:
            // At once: commands from the start-up period wait in a queue
            // (glfwPostEmptyEvent before glfwInit only reports a GLFW error).
            instance->StartListening([] { glfwPostEmptyEvent(); });
            break;
        }
    }

    // -------------------------------------------------
    // GUI settings
    // -------------------------------------------------

    const std::string settingsPath = DefaultSettingsPath();
    SettingsLoadResult loaded = LoadSettings(settingsPath);
    GuiSettings settings = loaded.settings;
    for (const std::string& warning : loaded.warnings)
        std::fprintf(stderr, "%s: %s\n", settingsPath.c_str(), warning.c_str());

    std::string sessionLanguage = settings.language;
    if (options.language != nullptr)
        sessionLanguage = std::strcmp(options.language, "pl") == 0 ? "pl" : "en";
    std::string sessionTheme = settings.theme;
    if (options.theme != nullptr)
        sessionTheme = std::strcmp(options.theme, "light") == 0 ? "light" : "dark";
    Loc::Get().SetLanguage(sessionLanguage == "pl" ? Language::Polish : Language::English);

    const char* const configuredApiUrl = std::getenv("PSU_API_URL");
    const bool apiUrlFromEnvironment = configuredApiUrl != nullptr && configuredApiUrl[0] != '\0';
    const std::string apiUrl = apiUrlFromEnvironment ? configuredApiUrl : settings.apiUrl;

    // -------------------------------------------------
    // GLFW
    // -------------------------------------------------

    if (!glfwInit())
    {
        std::fprintf(stderr, "%s", TR(Errors::TextId::GLFW));
        return 1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#if defined(GLFW_SCALE_TO_MONITOR)
    // X11/Windows: a window of logical size on HiDPI screens.
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
#endif

    // Wayland uses the application ID to associate the window with its
    // .desktop file and icon. The X11 hints keep the same identity when the
    // application is run through XWayland or in an X11 Plasma session.
#if defined(GLFW_WAYLAND_APP_ID)
    glfwWindowHintString(
        GLFW_WAYLAND_APP_ID,
        "io.github.pawel.msipsumonitor"
    );
#endif

#if defined(GLFW_X11_CLASS_NAME)
    glfwWindowHintString(
        GLFW_X11_CLASS_NAME,
        "io.github.pawel.msipsumonitor"
    );
#endif

#if defined(GLFW_X11_INSTANCE_NAME)
    glfwWindowHintString(
        GLFW_X11_INSTANCE_NAME,
        "io.github.pawel.msipsumonitor"
    );
#endif

    GLFWwindow* window = glfwCreateWindow(
        options.width,
        options.height,
        TR(Main::TextId::Title),
        nullptr,
        nullptr
    );

    if (!window)
    {
        std::fprintf(stderr, "%s", TR(Errors::TextId::Window));

        glfwTerminate();

        return 1;
    }

    glfwMakeContextCurrent(window);

    // On-demand rendering - vsync stays on, but frames are
    // produced only on input, new data or every 1 s.
    glfwSwapInterval(1);
    glfwSetWindowContentScaleCallback(window, OnContentScale);
    glfwSetCursorPosCallback(window, OnCursor);
    glfwSetMouseButtonCallback(window, OnMouseButton);
    glfwSetScrollCallback(window, OnScroll);
    glfwSetKeyCallback(window, OnKey);
    glfwSetCharCallback(window, OnChar);
    glfwSetWindowFocusCallback(window, OnFocus);
    glfwSetFramebufferSizeCallback(window, OnSize);


    // -------------------------------------------------
    // Dear ImGui
    // -------------------------------------------------

    IMGUI_CHECKVERSION();

    ImGui::CreateContext();
    ImPlot::CreateContext();


    ImGuiIO& io = ImGui::GetIO();
    // GUI settings are in settings.ini; the window layout is not saved.
    io.IniFilename = nullptr;

    // Font and glyph ranges
    static const ImWchar polish[] = {
    0x0020, 0x00FF, // Basic Latin + Latin-1 Supplement (ASCII, the degree sign)
    0x0100, 0x017F, // Latin Extended-A (Central European letters)
    0x2013, 0x2026, // dashes, quotes, ellipsis (UI typography)
    0x2264, 0x2265, // ≤ ≥
    0,              // Required end-of-ranges separator
    };

    io.Fonts->AddFontFromMemoryCompressedTTF(
        roboto_compressed_data,
        roboto_compressed_size,
        16.0f,
        nullptr,
        polish);


    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    ImPlotStyle& plotStyle = ImPlot::GetStyle();
    plotStyle.UseLocalTime = true;
    plotStyle.Use24HourClock = true;
    plotStyle.UseISO8601 = true;


    // -------------------------------------------------
    // Backendy
    // -------------------------------------------------

    ImGui_ImplGlfw_InitForOpenGL(
        window,
        true
    );

    ImGui_ImplOpenGL3_Init(
        "#version 130"
    );


    // -------------------------------------------------
    // Obiekty aplikacji
    // -------------------------------------------------

    PSU psu(apiUrl);
    psu.SetWakeCallback([] { glfwPostEmptyEvent(); });
    ApiClient api(apiUrl, [] { glfwPostEmptyEvent(); });

    AppContext context(psu, api, settings);
    context.settingsPath = settingsPath;
    context.settingsFileFound = loaded.fileFound;
    context.settingsWarnings = loaded.warnings;
    context.apiUrlFromEnvironment = apiUrlFromEnvironment;
    context.effectiveApiUrl = apiUrl;
    context.guiVersion = MSIPSU_VERSION;

    const auto applyLook = [&]() {
        const float autoScale = ComputeAutoScale(window, context.monitorScale);
        context.effectiveScale = options.scale > 0.0F ? options.scale
                               : settings.autoScale ? autoScale
                                                    : settings.manualScale;
        Theme::Apply(sessionTheme == "light" ? Theme::Kind::Light : Theme::Kind::Dark, context.effectiveScale);
        if (sessionTheme == "light")
            ImPlot::StyleColorsLight();
        else
            ImPlot::StyleColorsDark();
    };
    applyLook();

    if (!psu.Start())
        std::fprintf(stderr, "Cannot start the PSU API client.\n");
    api.Start();

    MainWindow mainWindow(context);
    if (!requestedView.empty())
    {
        MainWindow::View view;
        if (MainWindow::ParseView(requestedView.c_str(), view))
            mainWindow.SetView(view);
        else
            std::fprintf(stderr, "unknown view: %s\n", requestedView.c_str());
    }
    if (options.minimized)
        glfwIconifyWindow(window);
    if (options.tab != nullptr && !mainWindow.SelectAnalyticsTab(options.tab))
        std::fprintf(stderr, "unknown tab: %s\n", options.tab);
    if (options.selectEvent)
        mainWindow.SelectNewestEvent();
    if (options.selectSession)
        mainWindow.SelectNewestSession(options.sessionCompare);


    // -------------------------------------------------
    // Main loop
    // -------------------------------------------------

    const double startTime = glfwGetTime();
    int framesPending = 3;
    bool screenshotDone = false;
    while (!glfwWindowShouldClose(window))
    {
        // On-demand rendering. Wait for an event (input,
        // glfwPostEmptyEvent from API threads) for at most 1 s. New data = one
        // frame; user input = 3 frames (ImGui needs frames after an input state
        // change, e.g. hover -> click -> release).
        inputSeen = false;
        if (framesPending > 0)
            glfwPollEvents();
        else
            glfwWaitEventsTimeout(options.screenshot != nullptr ? 0.1 : 1.0);
        if (inputSeen)
            framesPending = 3;

        // Commands from later launches (widget click etc.).
        if (instance)
        {
            for (const std::string& message : instance->TakeMessages())
            {
                if (message.rfind("view ", 0) == 0)
                {
                    MainWindow::View view;
                    if (MainWindow::ParseView(message.c_str() + 5, view))
                        mainWindow.SetView(view);
                }
                RaiseWindow(window);
                framesPending = 3;
            }
        }
        if (framesPending > 0)
            --framesPending;

        if (contentScaleChanged)
        {
            contentScaleChanged = false;
            applyLook();
        }


        // ---------------------------------------------
        // Nowa klatka ImGui
        // ---------------------------------------------

        ImGui_ImplOpenGL3_NewFrame();

        ImGui_ImplGlfw_NewFrame();

        ImGui::NewFrame();


        // ---------------------------------------------
        // Nasza aplikacja
        // ---------------------------------------------

        mainWindow.Draw();

        // An active item (dragging, typing) needs smooth frames.
        if (ImGui::IsAnyItemActive() || io.WantTextInput)
            framesPending = std::max(framesPending, 1);


        // ---------------------------------------------
        // Renderowanie ImGui
        // ---------------------------------------------

        ImGui::Render();


        int displayWidth;
        int displayHeight;

        glfwGetFramebufferSize(
            window,
            &displayWidth,
            &displayHeight
        );

        glViewport(
            0,
            0,
            displayWidth,
            displayHeight
        );

        const ImVec4 background = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
        glClearColor(
            background.x,
            background.y,
            background.z,
            1.0f
        );

        glClear(GL_COLOR_BUFFER_BIT);


        ImGui_ImplOpenGL3_RenderDrawData(
            ImGui::GetDrawData()
        );

        // PNG export of a chart (Analytics) - read before the buffer swap.
        if (context.capture.pending)
        {
            context.capture.pending = false;
            std::string error;
            context.captureFailed = !CaptureRect(window, context.capture.minimum, context.capture.maximum,
                                                 context.capture.path, error);
            context.captureMessage = context.captureFailed ? error : context.capture.path;
            framesPending = std::max(framesPending, 1);
        }

        // Visual tests: capture the whole window after a delay and exit.
        if (options.screenshot != nullptr && !screenshotDone &&
            glfwGetTime() - startTime >= options.screenshotDelay)
        {
            std::string error;
            if (!CaptureRect(window, ImVec2(0, 0), io.DisplaySize, options.screenshot, error))
                std::fprintf(stderr, "screenshot: %s\n", error.c_str());
            screenshotDone = true;
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        }


        glfwSwapBuffers(window);

        // Settings changed in the Settings view: applied after the frame.
        if (context.settingsChanged)
        {
            context.settingsChanged = false;
            const bool languageChanged = settings.language != sessionLanguage;
            sessionLanguage = settings.language;
            sessionTheme = settings.theme;
            options.scale = 0.0F;
            if (languageChanged)
            {
                Loc::Get().SetLanguage(sessionLanguage == "pl" ? Language::Polish : Language::English);
                glfwSetWindowTitle(window, TR(Main::TextId::Title));
                mainWindow.RebuildViews();
                mainWindow.SetView(MainWindow::View::Settings);
            }
            applyLook();
            std::string error;
            if (SaveSettings(settingsPath, settings, error))
            {
                context.settingsFileFound = true;
                context.settingsSaveError.clear();
                context.settingsWarnings.clear();
            }
            else
            {
                context.settingsSaveError = error;
            }
            framesPending = std::max(framesPending, 2);
        }
    }


    // -------------------------------------------------
    // Cleanup
    // -------------------------------------------------

    api.Stop();

    psu.Stop();

    ImGui_ImplOpenGL3_Shutdown();

    ImGui_ImplGlfw_Shutdown();

    ImPlot::DestroyContext();

    ImGui::DestroyContext();

    glfwDestroyWindow(window);

    glfwTerminate();


    return 0;
}
