/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <string>

namespace cambold::viewer
{

// Acquire before constructing the window or opening any camera interfaces.
class SingleInstance final
{
  public:
    SingleInstance();
    ~SingleInstance();
    SingleInstance(const SingleInstance &) = delete;
    SingleInstance &operator=(const SingleInstance &) = delete;

    bool is_primary() const noexcept { return primary_; }
    void register_window(void *window);
    void activate_existing();
    bool take_activation_request();

  private:
    void release() noexcept;
    bool primary_ = false;
#ifdef _WIN32
    void *mutex_ = nullptr;
    void *activation_ = nullptr;
#else
    int lock_fd_ = -1;
    int socket_fd_ = -1;
    std::string socket_path_;
#endif
};

} // namespace cambold::viewer
