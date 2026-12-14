/* SPDX-License-Identifier: Apache-2.0 */
#include "single_instance.hpp"
#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <chrono>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#endif

namespace cambold::viewer
{
#ifdef _WIN32
namespace
{
constexpr wchar_t window_property[] = L"CamBold.Viewer.MainWindow";
}
#endif

SingleInstance::SingleInstance()
{
    try
    {
#ifdef _WIN32
        // Create the event first so a launch during initialization is retained.
        activation_ = CreateEventW(nullptr, FALSE, FALSE, L"Local\\CamBold.Viewer.Activate");
        if (!activation_)
            throw std::system_error(GetLastError(), std::system_category(), "Create Viewer activation event");
        mutex_ = CreateMutexW(nullptr, FALSE, L"Local\\CamBold.Viewer.Instance");
        const DWORD status = GetLastError();
        if (!mutex_)
            throw std::system_error(status, std::system_category(), "Create Viewer instance mutex");
        primary_ = status != ERROR_ALREADY_EXISTS;
#else
        const auto directory = "/tmp/cambold-viewer-" + std::to_string(getuid());
        if (mkdir(directory.c_str(), 0700) < 0 && errno != EEXIST)
            throw std::system_error(errno, std::generic_category(), "Create Viewer instance directory");
        struct stat info{};
        if (lstat(directory.c_str(), &info) < 0 || !S_ISDIR(info.st_mode) ||
            info.st_uid != getuid() || (info.st_mode & 0077))
            throw std::runtime_error("Unsafe Viewer instance directory");
        lock_fd_ = open((directory + "/instance.lock").c_str(),
                        O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (lock_fd_ < 0)
            throw std::system_error(errno, std::generic_category(), "Open Viewer instance lock");
        if (flock(lock_fd_, LOCK_EX | LOCK_NB) == 0)
            primary_ = true;
        else if (errno != EWOULDBLOCK && errno != EAGAIN)
            throw std::system_error(errno, std::generic_category(), "Lock Viewer instance");

        socket_fd_ = socket(AF_UNIX, SOCK_DGRAM, 0);
        if (socket_fd_ < 0 || fcntl(socket_fd_, F_SETFD, FD_CLOEXEC) < 0 ||
            fcntl(socket_fd_, F_SETFL, O_NONBLOCK) < 0)
            throw std::system_error(errno, std::generic_category(), "Create Viewer activation socket");
        socket_path_ = directory + "/activate.sock";
        if (primary_)
        {
            sockaddr_un address{};
            address.sun_family = AF_UNIX;
            std::strncpy(address.sun_path, socket_path_.c_str(), sizeof(address.sun_path) - 1);
            // The lock is never unlinked: other processes must lock the same inode.
            unlink(socket_path_.c_str());
            if (bind(socket_fd_, reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0)
                throw std::system_error(errno, std::generic_category(), "Bind Viewer activation socket");
        }
#endif
    }
    catch (...)
    {
        release();
        throw;
    }
}

SingleInstance::~SingleInstance() { release(); }

void SingleInstance::release() noexcept
{
#ifdef _WIN32
    if (mutex_) CloseHandle(mutex_);
    if (activation_) CloseHandle(activation_);
    mutex_ = activation_ = nullptr;
#else
    if (primary_ && !socket_path_.empty()) unlink(socket_path_.c_str());
    if (socket_fd_ >= 0) close(socket_fd_);
    if (lock_fd_ >= 0) close(lock_fd_);
    socket_fd_ = lock_fd_ = -1;
#endif
}

void SingleInstance::register_window(void *window)
{
#ifdef _WIN32
    if (!SetPropW(static_cast<HWND>(window), window_property, reinterpret_cast<HANDLE>(1)))
        throw std::system_error(GetLastError(), std::system_category(), "Register Viewer window");
#else
    (void)window;
#endif
}

void SingleInstance::activate_existing()
{
#ifdef _WIN32
    EnumWindows([](HWND window, LPARAM) -> BOOL {
        if (!GetPropW(window, window_property)) return TRUE;
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        AllowSetForegroundWindow(process);
        return FALSE;
    }, 0);
    SetEvent(activation_);
#else
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::strncpy(address.sun_path, socket_path_.c_str(), sizeof(address.sun_path) - 1);
    for (int attempt = 0; attempt < 20; ++attempt)
    {
        if (sendto(socket_fd_, "A", 1, 0, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 1)
            return;
        if (errno != ENOENT && errno != ECONNREFUSED && errno != EINTR) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
#endif
}

bool SingleInstance::take_activation_request()
{
#ifdef _WIN32
    return WaitForSingleObject(activation_, 0) == WAIT_OBJECT_0;
#else
    bool requested = false;
    char buffer[32];
    while (recv(socket_fd_, buffer, sizeof(buffer), 0) > 0) requested = true;
    return requested;
#endif
}

} // namespace cambold::viewer
