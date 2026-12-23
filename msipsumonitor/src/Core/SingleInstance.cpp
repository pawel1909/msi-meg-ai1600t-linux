#include "Core/SingleInstance.h"

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace
{
constexpr std::size_t MaximumMessage = 64;
constexpr int ConnectAttempts = 20;            // 20 × 100 ms
constexpr int ReplyTimeoutMs = 2000;

bool FillAddress(const std::string& path, sockaddr_un& address)
{
    std::memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path))
        return false;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1U);
    return true;
}

// The directory must belong to us and be inaccessible to others (/tmp).
bool EnsurePrivateDirectory(const std::string& directory, std::string& error)
{
    struct stat info {};
    if (::lstat(directory.c_str(), &info) != 0)
    {
        if (errno != ENOENT || ::mkdir(directory.c_str(), 0700) != 0 ||
            ::lstat(directory.c_str(), &info) != 0)
        {
            error = directory + ": " + std::strerror(errno);
            return false;
        }
    }
    if (!S_ISDIR(info.st_mode) || info.st_uid != ::getuid() || (info.st_mode & 0077U) != 0U)
    {
        error = directory + ": not a private directory owned by this user";
        return false;
    }
    return true;
}

bool SendAll(int descriptor, const std::string& text)
{
    std::size_t sent = 0;
    while (sent < text.size())
    {
        const ssize_t written = ::send(descriptor, text.data() + sent, text.size() - sent, MSG_NOSIGNAL);
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0)
            return false;
        sent += static_cast<std::size_t>(written);
    }
    return true;
}
} // namespace

SingleInstance::SingleInstance(std::string directory)
    : directory_(std::move(directory))
{
    lockPath_ = directory_ + "/msipsumonitor.lock";
    socketPath_ = directory_ + "/msipsumonitor.sock";
}

SingleInstance::~SingleInstance()
{
    if (thread_.joinable())
    {
        const char stop = 'x';
        (void)!::write(stopPipe_[1], &stop, 1);
        thread_.join();
    }
    for (int descriptor : stopPipe_)
        if (descriptor >= 0)
            ::close(descriptor);
    if (listenFd_ >= 0)
    {
        ::close(listenFd_);
        ::unlink(socketPath_.c_str());
    }
    if (lockFd_ >= 0)
        ::close(lockFd_);   // zwalnia flock
}

std::string SingleInstance::DefaultDirectory()
{
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    if (runtime != nullptr && runtime[0] == '/')
        return runtime;
    return "/tmp/msipsumonitor-" + std::to_string(::getuid());
}

bool SingleInstance::IsValidMessage(std::string_view message)
{
    if (message == "show")
        return true;
    if (message.size() <= 5 || message.size() > 32 || message.substr(0, 5) != "view ")
        return false;
    for (const char character : message.substr(5))
        if (!((character >= 'a' && character <= 'z') || character == '-'))
            return false;
    return true;
}

SingleInstance::Role SingleInstance::Acquire(const std::string& message, std::string& error)
{
    if (!EnsurePrivateDirectory(directory_, error))
        return Role::Disabled;
    sockaddr_un address {};
    if (!FillAddress(socketPath_, address))
    {
        error = "socket path too long: " + socketPath_;
        return Role::Disabled;
    }

    lockFd_ = ::open(lockPath_.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lockFd_ < 0)
    {
        error = lockPath_ + ": " + std::strerror(errno);
        return Role::Disabled;
    }
    if (::flock(lockFd_, LOCK_EX | LOCK_NB) == 0)
    {
        // First instance: remove an old socket (after a crash).
        ::unlink(socketPath_.c_str());
        listenFd_ = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        const mode_t previous = ::umask(0077);
        const bool bound = listenFd_ >= 0 &&
                           ::bind(listenFd_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 &&
                           ::listen(listenFd_, 4) == 0;
        ::umask(previous);
        if (!bound)
        {
            error = socketPath_ + ": " + std::strerror(errno);
            if (listenFd_ >= 0)
                ::close(listenFd_);
            listenFd_ = -1;
            return Role::Disabled;
        }
        return Role::Primary;
    }
    if (errno != EWOULDBLOCK)
    {
        error = lockPath_ + ": " + std::strerror(errno);
        ::close(lockFd_);
        lockFd_ = -1;
        return Role::Disabled;
    }
    ::close(lockFd_);
    lockFd_ = -1;

    // Second instance: the socket may not exist yet (the first one is just
    // starting), so try a few times.
    for (int attempt = 0; attempt < ConnectAttempts; ++attempt)
    {
        const int client = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (client < 0)
            break;
        if (::connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0)
        {
            bool delivered = message.empty() || SendAll(client, message + "\n");
            if (delivered && !message.empty())
            {
                // "ok" confirmation - the first instance received the command.
                pollfd waiting {client, POLLIN, 0};
                char reply[8] = {};
                delivered = ::poll(&waiting, 1, ReplyTimeoutMs) == 1 &&
                            ::recv(client, reply, sizeof(reply) - 1U, 0) > 0 &&
                            std::strncmp(reply, "ok", 2) == 0;
            }
            ::close(client);
            if (delivered)
                return Role::Secondary;
            error = "the running instance did not answer";
            return Role::Disabled;
        }
        ::close(client);
        ::usleep(100000);
    }
    error = "another instance holds the lock but does not listen on " + socketPath_;
    return Role::Disabled;
}

void SingleInstance::StartListening(std::function<void()> wake)
{
    if (listenFd_ < 0 || thread_.joinable())
        return;
    if (::pipe2(stopPipe_, O_CLOEXEC) != 0)
        return;
    wake_ = std::move(wake);
    thread_ = std::thread([this] { Listen(); });
}

void SingleInstance::Listen()
{
    for (;;)
    {
        pollfd descriptors[2] = {{listenFd_, POLLIN, 0}, {stopPipe_[0], POLLIN, 0}};
        if (::poll(descriptors, 2, -1) < 0)
        {
            if (errno == EINTR)
                continue;
            return;
        }
        if ((descriptors[1].revents & POLLIN) != 0)
            return;
        if ((descriptors[0].revents & POLLIN) == 0)
            continue;
        const int client = ::accept4(listenFd_, nullptr, nullptr, SOCK_CLOEXEC);
        if (client < 0)
            continue;
        // The same user only (the 0700 directory enforces it anyway).
        ucred credentials {};
        socklen_t length = sizeof(credentials);
        if (::getsockopt(client, SOL_SOCKET, SO_PEERCRED, &credentials, &length) != 0 ||
            credentials.uid != ::getuid())
        {
            ::close(client);
            continue;
        }
        std::string line;
        char buffer[MaximumMessage];
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        bool complete = false;
        while (!complete && line.size() <= MaximumMessage && std::chrono::steady_clock::now() < deadline)
        {
            pollfd waiting {client, POLLIN, 0};
            if (::poll(&waiting, 1, 200) != 1)
                continue;
            const ssize_t got = ::recv(client, buffer, sizeof(buffer), 0);
            if (got <= 0)
                break;
            line.append(buffer, static_cast<std::size_t>(got));
            const std::size_t newline = line.find('\n');
            if (newline != std::string::npos)
            {
                line.resize(newline);
                complete = true;
            }
        }
        if (complete && IsValidMessage(line))
        {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (messages_.size() < 16)
                    messages_.push_back(line);
            }
            (void)SendAll(client, "ok\n");
            if (wake_)
                wake_();
        }
        ::close(client);
    }
}

std::vector<std::string> SingleInstance::TakeMessages()
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> taken;
    taken.swap(messages_);
    return taken;
}
