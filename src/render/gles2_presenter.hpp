#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "fm2k/render.hpp"

namespace fm2k::render {

/// SDL2 + OpenGL ES 2.0 640x480 RGB555 presenter for RK3326 KMSDRM (Mali-G31) and desktop hosts.
/// Also handles /tmp/ttyd_screenshot.req -> /tmp/screenshot.png + /tmp/ttyd_screenshot.done.
class Gles2Presenter {
 public:
  Gles2Presenter() = default;
  ~Gles2Presenter();

  Gles2Presenter(const Gles2Presenter&) = delete;
  Gles2Presenter& operator=(const Gles2Presenter&) = delete;

  bool init(const char* title = "Power Root 3-0", bool fullscreen = false);
  void shutdown();

  /// Uploads `fb` (640x480 RGB555), draws fullscreen quad, fulfills /tmp/ttyd_screenshot.req
  /// via glReadPixels if present, and swaps buffers.
  void present(const Framebuffer555& fb);

  /// Polls SDL quit/escape events; returns false if quit was requested.
  bool poll_events();

  const std::string& video_driver() const { return video_driver_; }
  const std::string& gl_renderer() const { return gl_renderer_; }
  const std::string& gl_version() const { return gl_version_; }

 private:
  struct Impl;
  Impl* impl_ = nullptr;
  std::vector<uint8_t> rgba_scratch_;
  std::string video_driver_;
  std::string gl_renderer_;
  std::string gl_version_;
};

}  // namespace fm2k::render
