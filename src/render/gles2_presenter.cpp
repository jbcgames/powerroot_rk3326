#include "gles2_presenter.hpp"

#include <SDL.h>
#include <SDL_opengles2.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(__unix__)
#include <unistd.h>
#endif
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace fm2k::render {

namespace {

uint32_t png_crc32(const uint8_t* data, size_t len) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int b = 0; b < 8; ++b) {
      crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
  }
  return ~crc;
}

void write_be32(std::vector<uint8_t>& out, uint32_t v) {
  out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
  out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
  out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
  out.push_back(static_cast<uint8_t>(v & 0xFF));
}

void write_png_chunk(std::vector<uint8_t>& out, const char tag[4], const uint8_t* data, size_t len) {
  write_be32(out, static_cast<uint32_t>(len));
  const size_t tag_pos = out.size();
  out.insert(out.end(), tag, tag + 4);
  if (len > 0) {
    out.insert(out.end(), data, data + len);
  }
  const uint32_t crc = png_crc32(out.data() + tag_pos, 4 + len);
  write_be32(out, crc);
}

bool write_rgba_png_bottom_up(const char* path, int width, int height, const uint8_t* rgba_bottom_up) {
  std::vector<uint8_t> raw;
  raw.reserve(static_cast<size_t>(height) * (1 + static_cast<size_t>(width) * 4));
  for (int y = 0; y < height; ++y) {
    raw.push_back(0x00);
    const uint8_t* src_row = rgba_bottom_up +
                             static_cast<size_t>(height - 1 - y) * static_cast<size_t>(width) * 4;
    raw.insert(raw.end(), src_row, src_row + static_cast<size_t>(width) * 4);
  }

  uint32_t s1 = 1;
  uint32_t s2 = 0;
  for (uint8_t b : raw) {
    s1 = (s1 + b) % 65521u;
    s2 = (s2 + s1) % 65521u;
  }
  const uint32_t adler = (s2 << 16) | s1;

  std::vector<uint8_t> zlib_stream;
  zlib_stream.reserve(raw.size() + 64 + (raw.size() / 65535 + 1) * 5);
  zlib_stream.push_back(0x78);
  zlib_stream.push_back(0x01);

  size_t offset = 0;
  while (offset < raw.size() || offset == 0) {
    const size_t remain = raw.size() - offset;
    const uint16_t chunk_len = static_cast<uint16_t>(std::min<size_t>(remain, 65535));
    const bool is_final = (offset + chunk_len) >= raw.size();
    const uint16_t nlen = static_cast<uint16_t>(~chunk_len);

    zlib_stream.push_back(is_final ? 0x01 : 0x00);
    zlib_stream.push_back(static_cast<uint8_t>(chunk_len & 0xFF));
    zlib_stream.push_back(static_cast<uint8_t>((chunk_len >> 8) & 0xFF));
    zlib_stream.push_back(static_cast<uint8_t>(nlen & 0xFF));
    zlib_stream.push_back(static_cast<uint8_t>((nlen >> 8) & 0xFF));
    if (chunk_len > 0) {
      zlib_stream.insert(zlib_stream.end(), raw.data() + offset, raw.data() + offset + chunk_len);
    }
    offset += chunk_len;
    if (is_final) {
      break;
    }
  }
  write_be32(zlib_stream, adler);

  std::vector<uint8_t> png;
  static constexpr uint8_t kSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  png.insert(png.end(), kSig, kSig + 8);

  std::vector<uint8_t> ihdr;
  write_be32(ihdr, static_cast<uint32_t>(width));
  write_be32(ihdr, static_cast<uint32_t>(height));
  ihdr.push_back(8);
  ihdr.push_back(6);
  ihdr.push_back(0);
  ihdr.push_back(0);
  ihdr.push_back(0);
  write_png_chunk(png, "IHDR", ihdr.data(), ihdr.size());
  write_png_chunk(png, "IDAT", zlib_stream.data(), zlib_stream.size());
  write_png_chunk(png, "IEND", nullptr, 0);

  FILE* fp = std::fopen(path, "wb");
  if (!fp) {
    return false;
  }
  const size_t written = std::fwrite(png.data(), 1, png.size(), fp);
  std::fclose(fp);
  return written == png.size();
}

void maybe_fulfill_screenshot_request(int draw_w, int draw_h) {
#if defined(__unix__)
  if (access("/tmp/ttyd_screenshot.req", F_OK) != 0 || draw_w <= 0 || draw_h <= 0) {
    return;
  }
  std::vector<uint8_t> rgba(static_cast<size_t>(draw_w) * static_cast<size_t>(draw_h) * 4u);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, draw_w, draw_h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());

  if (write_rgba_png_bottom_up("/tmp/screenshot.png.tmp", draw_w, draw_h, rgba.data())) {
    std::rename("/tmp/screenshot.png.tmp", "/tmp/screenshot.png");
    unlink("/tmp/ttyd_screenshot.req");
    FILE* done_fp = std::fopen("/tmp/ttyd_screenshot.done", "wb");
    if (done_fp) {
      std::fputs("ok\n", done_fp);
      std::fclose(done_fp);
    }
  }
#else
  (void)draw_w;
  (void)draw_h;
#endif
}

GLuint compile_shader(GLenum type, const char* src) {
  const GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[512]{};
    glGetShaderInfoLog(s, sizeof(log), nullptr, log);
    std::fprintf(stderr, "GLES2 shader error: %s\n", log);
    glDeleteShader(s);
    return 0;
  }
  return s;
}

GLuint build_quad_program() {
  static constexpr const char* kVertSrc =
      "attribute vec2 aPos;\n"
      "attribute vec2 aUv;\n"
      "varying vec2 vUv;\n"
      "void main() {\n"
      "  vUv = aUv;\n"
      "  gl_Position = vec4(aPos, 0.0, 1.0);\n"
      "}\n";
  static constexpr const char* kFragSrc =
      "precision mediump float;\n"
      "varying vec2 vUv;\n"
      "uniform sampler2D uTex;\n"
      "void main() {\n"
      "  gl_FragColor = texture2D(uTex, vUv);\n"
      "}\n";

  const GLuint vs = compile_shader(GL_VERTEX_SHADER, kVertSrc);
  const GLuint fs = compile_shader(GL_FRAGMENT_SHADER, kFragSrc);
  if (!vs || !fs) {
    return 0;
  }
  const GLuint prog = glCreateProgram();
  glAttachShader(prog, vs);
  glAttachShader(prog, fs);
  glBindAttribLocation(prog, 0, "aPos");
  glBindAttribLocation(prog, 1, "aUv");
  glLinkProgram(prog);
  glDeleteShader(vs);
  glDeleteShader(fs);

  GLint ok = 0;
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[512]{};
    glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
    std::fprintf(stderr, "GLES2 link error: %s\n", log);
    glDeleteProgram(prog);
    return 0;
  }
  return prog;
}

}  // namespace

struct Gles2Presenter::Impl {
  SDL_Window* window = nullptr;
  SDL_GLContext gl_ctx = nullptr;
  GLuint program = 0;
  GLuint textures[2] = {0, 0};
  int tex_idx = 0;
  GLint tex_uniform = -1;
};

Gles2Presenter::~Gles2Presenter() {
  shutdown();
}

bool Gles2Presenter::init(const char* title, bool fullscreen) {
  shutdown();
  impl_ = new Impl();

#if defined(FM2K_TARGET_RK3326)
  // On dArkOS4Clone (Debian 13), libEGL.so.1 -> GLVND Mesa while libEGL.so -> libMali.so
  if (access("/usr/lib/aarch64-linux-gnu/libEGL.so", F_OK) == 0) {
    setenv("SDL_VIDEO_EGL_DRIVER", "/usr/lib/aarch64-linux-gnu/libEGL.so", 0);
    setenv("SDL_VIDEO_GL_DRIVER", "/usr/lib/aarch64-linux-gnu/libGLESv2.so", 0);
  }
  setenv("SDL_VIDEODRIVER", "kmsdrm", 0);
  fullscreen = true;
#endif

  if ((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) == 0) {
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
      std::fprintf(stderr, "SDL_InitSubSystem(VIDEO) failed: %s\n", SDL_GetError());
      shutdown();
      return false;
    }
  }

  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

  const Uint32 flags = fullscreen
                           ? (SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_SHOWN)
                           : (SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);

  impl_->window = SDL_CreateWindow(
      title ? title : "Power Root 3-0",
      SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
      kCanvasWidth, kCanvasHeight, flags);
  if (!impl_->window) {
    std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
    shutdown();
    return false;
  }

  SDL_ShowCursor(SDL_DISABLE);
  impl_->gl_ctx = SDL_GL_CreateContext(impl_->window);
  if (!impl_->gl_ctx) {
    std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
    shutdown();
    return false;
  }

  SDL_GL_SetSwapInterval(1);

  if (const char* drv = SDL_GetCurrentVideoDriver()) {
    video_driver_ = drv;
  }
  if (const auto* r = glGetString(GL_RENDERER)) {
    gl_renderer_ = reinterpret_cast<const char*>(r);
  }
  if (const auto* v = glGetString(GL_VERSION)) {
    gl_version_ = reinterpret_cast<const char*>(v);
  }

  impl_->program = build_quad_program();
  if (!impl_->program) {
    shutdown();
    return false;
  }
  impl_->tex_uniform = glGetUniformLocation(impl_->program, "uTex");

  glGenTextures(2, impl_->textures);
  for (int t = 0; t < 2; ++t) {
    glBindTexture(GL_TEXTURE_2D, impl_->textures[t]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, kCanvasWidth, kCanvasHeight, 0,
                 GL_RGB, GL_UNSIGNED_SHORT_5_6_5, nullptr);
  }
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);

  return true;
}

void Gles2Presenter::shutdown() {
  if (!impl_) {
    return;
  }
  if (impl_->textures[0] || impl_->textures[1]) {
    glDeleteTextures(2, impl_->textures);
  }
  if (impl_->program) {
    glDeleteProgram(impl_->program);
  }
  if (impl_->gl_ctx) {
    SDL_GL_DeleteContext(impl_->gl_ctx);
  }
  if (impl_->window) {
    SDL_DestroyWindow(impl_->window);
  }
  delete impl_;
  impl_ = nullptr;
}

void Gles2Presenter::present(const Framebuffer555& fb) {
  if (!impl_ || !impl_->window) {
    return;
  }
  rgba_scratch_.resize(static_cast<size_t>(kCanvasPixels) * sizeof(uint16_t));
#if defined(__aarch64__)
  const uint16_t* src16 = fb.pixels.data();
  uint16_t* dst16 = reinterpret_cast<uint16_t*>(rgba_scratch_.data());
  const uint16x8_t m_rg = vdupq_n_u16(0x7FE0u);
  const uint16x8_t m_g4 = vdupq_n_u16(0x0200u);
  const uint16x8_t m_b = vdupq_n_u16(0x001Fu);
  for (size_t i = 0; i < kCanvasPixels; i += 8) {
    const uint16x8_t p = vld1q_u16(src16 + i);
    const uint16x8_t out = vorrq_u16(
        vorrq_u16(vshlq_n_u16(vandq_u16(p, m_rg), 1), vshrq_n_u16(vandq_u16(p, m_g4), 4)),
        vandq_u16(p, m_b));
    vst1q_u16(dst16 + i, out);
  }
#else
  const uint32_t* src32 = reinterpret_cast<const uint32_t*>(fb.pixels.data());
  uint32_t* dst32 = reinterpret_cast<uint32_t*>(rgba_scratch_.data());
  constexpr size_t kPairs = kCanvasPixels / 2u;
  for (size_t i = 0; i < kPairs; ++i) {
    const uint32_t p = src32[i];
    dst32[i] = ((p & 0x7FE07FE0u) << 1) | ((p & 0x02000200u) >> 4) | (p & 0x001F001Fu);
  }
#endif

  int draw_w = kCanvasWidth;
  int draw_h = kCanvasHeight;
  SDL_GL_GetDrawableSize(impl_->window, &draw_w, &draw_h);

  glViewport(0, 0, draw_w, draw_h);
  glClear(GL_COLOR_BUFFER_BIT);

  glUseProgram(impl_->program);
  glActiveTexture(GL_TEXTURE0);
  const GLuint tex = impl_->textures[impl_->tex_idx];
  impl_->tex_idx ^= 1;
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kCanvasWidth, kCanvasHeight,
                  GL_RGB, GL_UNSIGNED_SHORT_5_6_5, rgba_scratch_.data());
  glUniform1i(impl_->tex_uniform, 0);

  static constexpr GLfloat kQuadVerts[] = {
      -1.0f, -1.0f, 0.0f, 1.0f,
       1.0f, -1.0f, 1.0f, 1.0f,
      -1.0f,  1.0f, 0.0f, 0.0f,
       1.0f,  1.0f, 1.0f, 0.0f,
  };
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), kQuadVerts);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), kQuadVerts + 2);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

  maybe_fulfill_screenshot_request(draw_w, draw_h);
  SDL_GL_SwapWindow(impl_->window);
}

bool Gles2Presenter::poll_events() {
  SDL_Event ev;
  while (SDL_PollEvent(&ev)) {
    if (ev.type == SDL_QUIT) {
      return false;
    }
    if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE) {
      return false;
    }
  }
  return true;
}

}  // namespace fm2k::render
