#pragma once

// One MsiPsuMonitor instance per user.
//
// The first instance (Primary) holds an flock lock on
//   $XDG_RUNTIME_DIR/msipsumonitor.lock
// and listens on the AF_UNIX socket
//   $XDG_RUNTIME_DIR/msipsumonitor.sock
// (without $XDG_RUNTIME_DIR: /tmp/msipsumonitor-<uid>/, a 0700 directory
// checked for its owner). A later start (e.g. a widget click, a second
// menu click) sends a one-line command ("show", "view events")
// and exits; the first instance restores its window.
//
// The socket is accessible only to its owner (directory 0700, socket 0600);
// commands are short and validated (unknown = ignored).

#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

class SingleInstance
{
public:
    enum class Role
    {
        Primary,    // this instance shows the window
        Secondary,  // another instance is running and received the command - exit
        Disabled    // could not be determined (error) - run standalone
    };

    explicit SingleInstance(std::string directory = DefaultDirectory());
    ~SingleInstance();
    SingleInstance(const SingleInstance&) = delete;
    SingleInstance& operator=(const SingleInstance&) = delete;

    // Socket directory: $XDG_RUNTIME_DIR or /tmp/msipsumonitor-<uid>.
    [[nodiscard]] static std::string DefaultDirectory();

    // Tries to become the first instance. When another is running, sends it
    // message (empty = send nothing) and returns Secondary.
    [[nodiscard]] Role Acquire(const std::string& message, std::string& error);

    // Primary: thread receiving commands; wake() after every command
    // (e.g. glfwPostEmptyEvent - safe from another thread).
    void StartListening(std::function<void()> wake);

    // Primary: commands received since the last call.
    [[nodiscard]] std::vector<std::string> TakeMessages();

    [[nodiscard]] const std::string& SocketPath() const noexcept { return socketPath_; }

    // A valid protocol command: "show" or "view <name a-z>".
    [[nodiscard]] static bool IsValidMessage(std::string_view message);

private:
    void Listen();

    std::string directory_;
    std::string lockPath_;
    std::string socketPath_;
    int lockFd_ = -1;
    int listenFd_ = -1;
    int stopPipe_[2] = {-1, -1};
    std::thread thread_;
    std::function<void()> wake_;
    std::mutex mutex_;
    std::vector<std::string> messages_;
};
