// msipsumonitor:// URLs, single instance (AF_UNIX socket + flock)
// and the autostart file. No window and no GLFW.
#include "Core/Autostart.h"
#include "Core/Launch.h"
#include "Core/SingleInstance.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#include <sys/stat.h>
#include <unistd.h>

namespace
{
int failures = 0;

void Check(bool condition, const char* text, int line)
{
    if (!condition)
    {
        std::fprintf(stderr, "test_integration_desktop.cpp:%d: failure: %s\n", line, text);
        ++failures;
    }
}
#define CHECK(condition) Check((condition), #condition, __LINE__)

std::string TemporaryDirectory()
{
    char pattern[] = "/tmp/msipsu-test-XXXXXX";
    const char* made = ::mkdtemp(pattern);
    return made != nullptr ? made : "";
}

void TestLaunchUrl()
{
    CHECK(IsLaunchUrl("msipsumonitor://launch"));
    CHECK(IsLaunchUrl("MsiPsuMonitor://launch"));
    CHECK(!IsLaunchUrl("--view"));
    CHECK(!IsLaunchUrl("http://example"));

    LaunchRequest request = ParseLaunchUrl("msipsumonitor://launch");
    CHECK(request.isUrl && request.view.empty() && request.warning.empty());
    request = ParseLaunchUrl("msipsumonitor://");
    CHECK(request.isUrl && request.view.empty() && request.warning.empty());
    request = ParseLaunchUrl("msipsumonitor:");
    CHECK(request.isUrl && request.view.empty() && request.warning.empty());
    request = ParseLaunchUrl("msipsumonitor://launch/");
    CHECK(request.view.empty() && request.warning.empty());
    request = ParseLaunchUrl("msipsumonitor://view/events");
    CHECK(request.view == "events" && request.warning.empty());
    request = ParseLaunchUrl("msipsumonitor://view/sessions?x=1#y");
    CHECK(request.view == "sessions" && request.warning.empty());
    // Unrecognised URL: a warning, but it starts like launch.
    request = ParseLaunchUrl("msipsumonitor://view/../../etc");
    CHECK(request.view.empty() && !request.warning.empty());
    request = ParseLaunchUrl("msipsumonitor://format-disk");
    CHECK(request.view.empty() && !request.warning.empty());
    request = ParseLaunchUrl("msipsumonitor://view/EVENTS");
    CHECK(request.view.empty() && !request.warning.empty());

    CHECK(LaunchMessage("") == "show");
    CHECK(LaunchMessage("events") == "view events");
    CHECK(SingleInstance::IsValidMessage("show"));
    CHECK(SingleInstance::IsValidMessage("view events"));
    CHECK(!SingleInstance::IsValidMessage("view "));
    CHECK(!SingleInstance::IsValidMessage("view ../x"));
    CHECK(!SingleInstance::IsValidMessage("quit"));
}

void TestSingleInstance()
{
    const std::string directory = TemporaryDirectory();
    CHECK(!directory.empty());
    std::atomic<int> wakes{0};
    {
        SingleInstance primary(directory);
        std::string error;
        CHECK(primary.Acquire("show", error) == SingleInstance::Role::Primary);
        primary.StartListening([&wakes] { ++wakes; });

        SingleInstance second(directory);
        CHECK(second.Acquire("view events", error) == SingleInstance::Role::Secondary);
        SingleInstance third(directory);
        CHECK(third.Acquire("show", error) == SingleInstance::Role::Secondary);
        // Autostart with the window running: sends nothing.
        SingleInstance quiet(directory);
        CHECK(quiet.Acquire("", error) == SingleInstance::Role::Secondary);

        std::vector<std::string> messages;
        for (int attempt = 0; attempt < 50 && messages.size() < 2; ++attempt)
        {
            for (const std::string& message : primary.TakeMessages())
                messages.push_back(message);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        CHECK(messages.size() == 2);
        CHECK(!messages.empty() && messages[0] == "view events");
        CHECK(messages.size() > 1 && messages[1] == "show");
        CHECK(wakes.load() == 2);
        struct stat info {};
        CHECK(::stat(primary.SocketPath().c_str(), &info) == 0 && (info.st_mode & 0077U) == 0U);
    }
    // After the first instance closes, the next one is first again.
    {
        SingleInstance next(directory);
        std::string error;
        CHECK(next.Acquire("show", error) == SingleInstance::Role::Primary);
    }
    // A directory accessible to others (e.g. /tmp without 0700) is rejected.
    {
        const std::string open = TemporaryDirectory();
        ::chmod(open.c_str(), 0755);
        SingleInstance unsafe(open);
        std::string error;
        CHECK(unsafe.Acquire("show", error) == SingleInstance::Role::Disabled);
        CHECK(!error.empty());
        ::rmdir(open.c_str());
    }
    std::string command = "rm -rf '" + directory + "'";
    CHECK(std::system(command.c_str()) == 0);
}

void TestAutostart()
{
    const std::string directory = TemporaryDirectory();
    ::setenv("XDG_CONFIG_HOME", directory.c_str(), 1);
    const std::string path = AutostartPath();
    CHECK(path == directory + "/autostart/io.github.pawel.msipsumonitor.desktop");
    CHECK(!IsAutostartEnabled(path));
    std::string error;
    CHECK(EnableAutostart(path, error));
    CHECK(IsAutostartEnabled(path));
    std::ifstream in(path);
    std::stringstream content;
    content << in.rdbuf();
    CHECK(content.str().find("Exec=msipsumonitor --minimized\n") != std::string::npos);
    CHECK(content.str().rfind("[Desktop Entry]\n", 0) == 0);
    CHECK(EnableAutostart(path, error));   // again - no error
    CHECK(DisableAutostart(path, error));
    CHECK(!IsAutostartEnabled(path));
    CHECK(DisableAutostart(path, error));  // missing file = success
    ::unsetenv("XDG_CONFIG_HOME");
    ::setenv("HOME", directory.c_str(), 1);
    CHECK(AutostartPath() == directory + "/.config/autostart/io.github.pawel.msipsumonitor.desktop");
    std::string command = "rm -rf '" + directory + "'";
    CHECK(std::system(command.c_str()) == 0);
}
} // namespace

int main()
{
    TestLaunchUrl();
    TestSingleInstance();
    TestAutostart();
    if (failures == 0)
        std::printf("test_integration_desktop: OK\n");
    return failures == 0 ? 0 : 1;
}
