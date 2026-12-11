#include <SDL.h>
#include <SDL_opengles2.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(__unix__)
#include <unistd.h>
#endif

namespace {

constexpr int kLogicalW = 640;
constexpr int kLogicalH = 480;

volatile std::sig_atomic_t g_quit_requested = 0;

void handle_signal(int) {
    g_quit_requested = 1;
}

// Pack 5-bit per channel RGB555 (X1R5G5B5, matching FM2K CreateDIBSection 16-bit BI_RGB)
constexpr uint16_t rgb555(uint8_t r5, uint8_t g5, uint8_t b5) {
    return static_cast<uint16_t>(((r5 & 0x1F) << 10) | ((g5 & 0x1F) << 5) | (b5 & 0x1F));
}

constexpr uint32_t rgb555_to_rgba8888(uint16_t c) {
    const uint8_t r5 = static_cast<uint8_t>((c >> 10) & 0x1F);
    const uint8_t g5 = static_cast<uint8_t>((c >> 5) & 0x1F);
    const uint8_t b5 = static_cast<uint8_t>(c & 0x1F);
    const uint8_t r8 = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
    const uint8_t g8 = static_cast<uint8_t>((g5 << 3) | (g5 >> 2));
    const uint8_t b8 = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
    // Little-endian ABGR in uint32_t -> R, G, B, A bytes in memory
    return (0xFFu << 24) | (static_cast<uint32_t>(b8) << 16) |
           (static_cast<uint32_t>(g8) << 8) | static_cast<uint32_t>(r8);
}

// Compact 5x7 uppercase/ASCII bitmap glyphs for diagnostic HUD
struct Glyph {
    char ch;
    uint8_t rows[7];
};

constexpr Glyph kFont[] = {
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}},
    {':', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}},
    {'/', {0x01, 0x02, 0x04, 0x04, 0x08, 0x10, 0x00}},
    {'_', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}},
    {'[', {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}},
    {']', {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}},
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
    {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}},
    {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
    {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
    {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
    {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
    {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
    {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},
    {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
    {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
    {'N', {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},
    {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
    {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}},
    {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},
    {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
};

const uint8_t* find_glyph(char c) {
    if (c >= 'a' && c <= 'z') {
        c = static_cast<char>(c - 'a' + 'A');
    }
    for (const auto& g : kFont) {
        if (g.ch == c) {
            return g.rows;
        }
    }
    return kFont[0].rows;
}

void put_pixel(std::vector<uint16_t>& fb, int x, int y, uint16_t color) {
    if (x >= 0 && x < kLogicalW && y >= 0 && y < kLogicalH) {
        fb[static_cast<size_t>(y) * kLogicalW + static_cast<size_t>(x)] = color;
    }
}

void fill_rect(std::vector<uint16_t>& fb, int x, int y, int w, int h, uint16_t color) {
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(kLogicalW, x + w);
    const int y1 = std::min(kLogicalH, y + h);
    for (int py = y0; py < y1; ++py) {
        uint16_t* row = fb.data() + static_cast<size_t>(py) * kLogicalW;
        for (int px = x0; px < x1; ++px) {
            row[px] = color;
        }
    }
}

void draw_text(std::vector<uint16_t>& fb, int x, int y, const std::string& text,
               uint16_t fg, uint16_t bg, int scale = 2) {
    const int adv = 6 * scale;
    for (size_t i = 0; i < text.size(); ++i) {
        const uint8_t* rows = find_glyph(text[i]);
        const int gx = x + static_cast<int>(i) * adv;
        fill_rect(fb, gx, y, 6 * scale, 8 * scale, bg);
        for (int ry = 0; ry < 7; ++ry) {
            for (int rx = 0; rx < 5; ++rx) {
                if (rows[ry] & (1u << (4 - rx))) {
                    fill_rect(fb, gx + rx * scale, y + ry * scale, scale, scale, fg);
                }
            }
        }
    }
}

void render_test_pattern(std::vector<uint16_t>& fb, uint64_t frame_idx, double fps,
                         const char* video_drv, const std::string& pad_name,
                         const std::string& pad_state) {
    const uint16_t bg = rgb555(2, 3, 5);
    const uint16_t grid = rgb555(5, 6, 9);
    std::fill(fb.begin(), fb.end(), bg);

    // 32x32 background grid
    for (int y = 0; y < kLogicalH; ++y) {
        for (int x = 0; x < kLogicalW; ++x) {
            if ((x % 32 == 0) || (y % 32 == 0)) {
                put_pixel(fb, x, y, grid);
            }
        }
    }

    // Top 8 SMPTE-style RGB555 color bars
    const std::array<uint16_t, 8> bars = {
        rgb555(31, 31, 31), // White
        rgb555(31, 31, 0),  // Yellow
        rgb555(0, 31, 31),  // Cyan
        rgb555(0, 31, 0),   // Green
        rgb555(31, 0, 31),  // Magenta
        rgb555(31, 0, 0),   // Red
        rgb555(0, 0, 31),   // Blue
        rgb555(0, 0, 0),    // Black
    };
    for (int i = 0; i < 8; ++i) {
        fill_rect(fb, 32 + i * 72, 24, 72, 88, bars[static_cast<size_t>(i)]);
    }

    // 32-step RGB555 ramps (proving 5-bit per channel precision)
    for (int step = 0; step < 32; ++step) {
        const uint8_t v = static_cast<uint8_t>(step);
        const int x = 32 + step * 18;
        fill_rect(fb, x, 128, 18, 22, rgb555(v, 0, 0));
        fill_rect(fb, x, 154, 18, 22, rgb555(0, v, 0));
        fill_rect(fb, x, 180, 18, 22, rgb555(0, 0, v));
        fill_rect(fb, x, 206, 18, 22, rgb555(v, v, v));
    }

    // Animated RGB555 bar proving live 60 FPS frame progression
    const int track_w = 576 - 32;
    const int period = track_w * 2;
    const int phase = static_cast<int>((frame_idx * 4) % static_cast<uint64_t>(period));
    const int bx = 32 + (phase < track_w ? phase : period - phase);
    fill_rect(fb, 32, 246, 576, 20, rgb555(4, 4, 6));
    fill_rect(fb, bx, 246, 32, 20, rgb555(31, 20, 0));

    // Diagnostic HUD
    const uint16_t hud_bg = rgb555(1, 2, 4);
    const uint16_t white = rgb555(31, 31, 31);
    const uint16_t cyan = rgb555(0, 31, 31);
    const uint16_t yellow = rgb555(31, 31, 0);
    const uint16_t green = rgb555(8, 31, 8);

    char line1[96];
    std::snprintf(line1, sizeof(line1), "POWER ROOT 3-0 // RK3326 SMOKE TEST");
    char line2[96];
    std::snprintf(line2, sizeof(line2), "MODE: 640X480 RGB555  DRV: %s", video_drv ? video_drv : "UNKNOWN");
    char line3[96];
    std::snprintf(line3, sizeof(line3), "FRAME: %llu   FPS: %.1f",
                  static_cast<unsigned long long>(frame_idx), fps);
    char line4[96];
    std::snprintf(line4, sizeof(line4), "PAD: %s", pad_name.c_str());
    char line5[96];
    std::snprintf(line5, sizeof(line5), "INPUT: %s", pad_state.c_str());

    draw_text(fb, 32, 286, line1, yellow, hud_bg, 2);
    draw_text(fb, 32, 312, line2, cyan, hud_bg, 2);
    draw_text(fb, 32, 338, line3, white, hud_bg, 2);
    draw_text(fb, 32, 364, line4, green, hud_bg, 2);
    draw_text(fb, 32, 390, line5, white, hud_bg, 2);
    draw_text(fb, 32, 424, "TOP-LEFT [0,0] TO BOTTOM-RIGHT [639,479]", cyan, hud_bg, 2);

    // Outer 1px white border + cyan corner L-brackets to verify zero cropping/rotation
    for (int x = 0; x < kLogicalW; ++x) {
        put_pixel(fb, x, 0, white);
        put_pixel(fb, x, kLogicalH - 1, white);
    }
    for (int y = 0; y < kLogicalH; ++y) {
        put_pixel(fb, 0, y, white);
        put_pixel(fb, kLogicalW - 1, y, white);
    }
    fill_rect(fb, 2, 2, 24, 3, cyan);
    fill_rect(fb, 2, 2, 3, 24, cyan);
    fill_rect(fb, kLogicalW - 26, 2, 24, 3, cyan);
    fill_rect(fb, kLogicalW - 5, 2, 3, 24, cyan);
    fill_rect(fb, 2, kLogicalH - 5, 24, 3, cyan);
    fill_rect(fb, 2, kLogicalH - 26, 3, 24, cyan);
    fill_rect(fb, kLogicalW - 26, kLogicalH - 5, 24, 3, cyan);
    fill_rect(fb, kLogicalW - 5, kLogicalH - 26, 3, 24, cyan);
}

// --- Minimal zero-dependency uncompressed PNG writer for /tmp/screenshot.png ---
uint32_t crc32_update(uint32_t crc, const uint8_t* data, size_t len) {
    crc = ~crc;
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
    const uint32_t crc = crc32_update(0, out.data() + tag_pos, 4 + len);
    write_be32(out, crc);
}

bool write_rgba_png_file(const char* path, int width, int height, const uint8_t* rgba_bottom_up) {
    std::vector<uint8_t> raw;
    raw.reserve(static_cast<size_t>(height) * (1 + static_cast<size_t>(width) * 4));
    for (int y = 0; y < height; ++y) {
        raw.push_back(0x00); // PNG filter type 0 (None)
        const uint8_t* src_row = rgba_bottom_up + static_cast<size_t>(height - 1 - y) * static_cast<size_t>(width) * 4;
        raw.insert(raw.end(), src_row, src_row + static_cast<size_t>(width) * 4);
    }

    // Adler-32 over raw scanlines
    uint32_t s1 = 1;
    uint32_t s2 = 0;
    for (uint8_t b : raw) {
        s1 = (s1 + b) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    const uint32_t adler = (s2 << 16) | s1;

    // Valid zlib wrapper around uncompressed DEFLATE stored blocks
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
    ihdr.push_back(8); // bit depth
    ihdr.push_back(6); // RGBA
    ihdr.push_back(0); // compression
    ihdr.push_back(0); // filter
    ihdr.push_back(0); // interlace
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
    if (access("/tmp/ttyd_screenshot.req", F_OK) != 0) {
        return;
    }
    if (draw_w <= 0 || draw_h <= 0) {
        return;
    }
    std::vector<uint8_t> rgba(static_cast<size_t>(draw_w) * static_cast<size_t>(draw_h) * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, draw_w, draw_h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());

    if (write_rgba_png_file("/tmp/screenshot.png.tmp", draw_w, draw_h, rgba.data())) {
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
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &src, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = {};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        std::fprintf(stderr, "Shader compile error: %s\n", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint create_quad_program() {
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
    GLuint prog = glCreateProgram();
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
        char log[512] = {};
        glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
        std::fprintf(stderr, "Program link error: %s\n", log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

} // namespace

int main(int argc, char** argv) {
    uint64_t max_frames = 0;
    double max_seconds = 0.0;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--max-frames") == 0 && i + 1 < argc) {
            max_frames = static_cast<uint64_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
            max_seconds = std::strtod(argv[++i], nullptr);
        }
    }

    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

#if defined(FM2K_TARGET_RK3326)
    // On dArkOS4Clone (Debian 13), libEGL.so.1 points to GLVND Mesa whereas libEGL.so -> libMali.so
    if (access("/usr/lib/aarch64-linux-gnu/libEGL.so", F_OK) == 0) {
        setenv("SDL_VIDEO_EGL_DRIVER", "/usr/lib/aarch64-linux-gnu/libEGL.so", 0);
        setenv("SDL_VIDEO_GL_DRIVER", "/usr/lib/aarch64-linux-gnu/libGLESv2.so", 0);
    }
    setenv("SDL_VIDEODRIVER", "kmsdrm", 0);
#endif

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_GameControllerAddMappingsFromFile("/opt/system/Tools/PortMaster/gamecontrollerdb.txt");
    SDL_GameControllerAddMappingsFromFile("gamecontrollerdb.txt");

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

#if defined(FM2K_TARGET_RK3326)
    const Uint32 win_flags = SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_SHOWN;
#else
    const Uint32 win_flags = SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
#endif

    SDL_Window* window = SDL_CreateWindow(
        "Power Root 3-0 - RK3326 Smoke Test",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        kLogicalW, kLogicalH, win_flags);
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    SDL_ShowCursor(SDL_DISABLE);

    SDL_GLContext gl_ctx = SDL_GL_CreateContext(window);
    if (!gl_ctx) {
        std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    SDL_GL_SetSwapInterval(1);

    const char* video_drv = SDL_GetCurrentVideoDriver();
    std::printf("SDL Video Driver: %s\n", video_drv ? video_drv : "unknown");
    std::printf("GL_VENDOR: %s\n", reinterpret_cast<const char*>(glGetString(GL_VENDOR)));
    std::printf("GL_RENDERER: %s\n", reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
    std::printf("GL_VERSION: %s\n", reinterpret_cast<const char*>(glGetString(GL_VERSION)));
    std::fflush(stdout);

    SDL_GameController* pad = nullptr;
    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        if (SDL_IsGameController(i)) {
            pad = SDL_GameControllerOpen(i);
            if (pad) {
                break;
            }
        }
    }

    const GLuint prog = create_quad_program();
    if (!prog) {
        if (pad) SDL_GameControllerClose(pad);
        SDL_GL_DeleteContext(gl_ctx);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kLogicalW, kLogicalH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    static constexpr GLfloat kQuadVerts[] = {
        -1.0f, -1.0f, 0.0f, 1.0f,
         1.0f, -1.0f, 1.0f, 1.0f,
        -1.0f,  1.0f, 0.0f, 0.0f,
         1.0f,  1.0f, 1.0f, 0.0f,
    };

    std::vector<uint16_t> fb_rgb555(static_cast<size_t>(kLogicalW) * kLogicalH, 0);
    std::vector<uint32_t> fb_rgba8888(static_cast<size_t>(kLogicalW) * kLogicalH, 0);

    const auto start_tp = std::chrono::steady_clock::now();
    auto fps_tp = start_tp;
    uint64_t fps_frames = 0;
    double measured_fps = 60.0;
    uint64_t frame_idx = 0;

    while (!g_quit_requested) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                g_quit_requested = 1;
            } else if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE) {
                g_quit_requested = 1;
            } else if (ev.type == SDL_CONTROLLERDEVICEADDED && !pad) {
                if (SDL_IsGameController(ev.cdevice.which)) {
                    pad = SDL_GameControllerOpen(ev.cdevice.which);
                }
            }
        }

        std::string pad_name = pad && SDL_GameControllerName(pad) ? SDL_GameControllerName(pad) : "NONE";
        std::string pad_state = "IDLE";
        if (pad) {
            std::string pressed;
            if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP)) pressed += "U ";
            if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) pressed += "D ";
            if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) pressed += "L ";
            if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) pressed += "R ";
            if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_A)) pressed += "A ";
            if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_B)) pressed += "B ";
            if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_X)) pressed += "X ";
            if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_Y)) pressed += "Y ";
            if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START)) pressed += "ST ";
            if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK)) pressed += "SEL ";
            if (!pressed.empty()) {
                pad_state = pressed;
            }
        }

        render_test_pattern(fb_rgb555, frame_idx, measured_fps, video_drv, pad_name, pad_state);
        for (size_t i = 0; i < fb_rgb555.size(); ++i) {
            fb_rgba8888[i] = rgb555_to_rgba8888(fb_rgb555[i]);
        }

        int draw_w = kLogicalW;
        int draw_h = kLogicalH;
        SDL_GL_GetDrawableSize(window, &draw_w, &draw_h);

        glViewport(0, 0, draw_w, draw_h);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        glUseProgram(prog);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kLogicalW, kLogicalH,
                        GL_RGBA, GL_UNSIGNED_BYTE, fb_rgba8888.data());
        glUniform1i(glGetUniformLocation(prog, "uTex"), 0);

        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), kQuadVerts);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), kQuadVerts + 2);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

        maybe_fulfill_screenshot_request(draw_w, draw_h);
        SDL_GL_SwapWindow(window);

        ++frame_idx;
        ++fps_frames;

        const auto now = std::chrono::steady_clock::now();
        const double fps_elapsed = std::chrono::duration<double>(now - fps_tp).count();
        if (fps_elapsed >= 0.5) {
            measured_fps = static_cast<double>(fps_frames) / fps_elapsed;
            fps_frames = 0;
            fps_tp = now;
        }

        if (max_frames > 0 && frame_idx >= max_frames) {
            break;
        }
        if (max_seconds > 0.0) {
            const double total_elapsed = std::chrono::duration<double>(now - start_tp).count();
            if (total_elapsed >= max_seconds) {
                break;
            }
        }
    }

    glDeleteTextures(1, &tex);
    glDeleteProgram(prog);
    if (pad) {
        SDL_GameControllerClose(pad);
    }
    SDL_GL_DeleteContext(gl_ctx);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
