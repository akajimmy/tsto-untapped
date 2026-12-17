// The 50 GL imports, bound by name.
//
// Desktop GL exports most GLES2 entry points under identical names and
// signatures, so once a context is current the loader can ask the GL driver for
// each symbol directly. That makes this whole layer cost no code per symbol --
// the same trick as looking libc up in the host CRT, one level down.
//
// Whatever does not come back is the genuinely ES-only tail (the fixed-function
// GLESv1_CM calls, and the float-suffixed ES variants like glOrthof that
// desktop GL spells without the f). Those are the ones worth hand-writing, and
// arc_host lists them by name rather than making us guess in advance.
//
// Two entry points are not pass-through, because the *language* differs where
// the API does not: an engine written for GLES2 hands the driver GLSL ES, and
// desktop GLSL rejects it over precision qualifiers alone. A rejected shader
// does not raise anything -- the program links to nothing, every uniform
// location comes back as -1, and the frame draws a black screen with a full
// set of draw calls behind it. So shader source is translated on the way
// through, and a compile or link that still fails says so.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "arm64_context.h"
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include "gl_queue.h"
#include "settings_panel.h"
#include "shim.h"

#if defined(ARC_HAVE_SDL2)
#include <SDL.h>
#endif
#if defined(_WIN32)
#include <windows.h>  // RtlCaptureStackBackTrace, for the [gl] call chains (local, 2026-11-30)
#endif

namespace arc {

#if defined(_WIN32)
// Whether every byte of first..last can be read, found by reading one byte of each 4 KB page under a fault guard. Used
// for the draws' client memory here and for every field the mods read (mods\game_pc.cpp).
//
// The reads must stay in a function of their own that is never inlined (2026-12-16): clang guards only the CALLS inside
// a __try block. With the reads written in the block itself it left the guard out of the program, and the first
// unreadable page ended the game (case weather-source). ShimCheckReadGuard tries it at every start.
static __declspec(noinline) void TouchPages(uintptr_t first, uintptr_t last) {
  for (uintptr_t at = first;;) {
    (void)*reinterpret_cast<const volatile char*>(at);
    if ((at >> 12) == (last >> 12)) return;
    at = ((at >> 12) + 1) << 12;
  }
}
static int TouchFilter(const EXCEPTION_POINTERS* e) {
  const EXCEPTION_RECORD* r = e->ExceptionRecord;
  if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || r->ExceptionCode == EXCEPTION_IN_PAGE_ERROR)
    return EXCEPTION_EXECUTE_HANDLER;
  if (r->ExceptionCode == STATUS_GUARD_PAGE_VIOLATION) {  // put the guard back: the read used it up
    void* at = reinterpret_cast<void*>(r->ExceptionInformation[1]);
    MEMORY_BASIC_INFORMATION info;
    DWORD old;
    if (VirtualQuery(at, &info, sizeof info) && info.State == MEM_COMMIT)
      VirtualProtect(at, 1, info.Protect | PAGE_GUARD, &old);
    return EXCEPTION_EXECUTE_HANDLER;
  }
  return EXCEPTION_CONTINUE_SEARCH;
}
__declspec(noinline) bool TouchReadable(uint64_t first, uint64_t last) {
  if (first < 0x10000 || last >= 0x7fffffff0000ull || last < first) return false;
  __try {
    TouchPages(first, last);
    return true;
  } __except (TouchFilter(GetExceptionInformation())) {
    return false;
  }
}
// At every start, before anything relies on it: a readable page followed by one that is not, and one with a guard
// that must still be there afterwards.
void ShimCheckReadGuard() {
  char* p = static_cast<char*>(VirtualAlloc(nullptr, 0x3000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!p) return;
  DWORD old;
  VirtualProtect(p + 0x1000, 0x1000, PAGE_NOACCESS, &old);
  VirtualProtect(p + 0x2000, 0x1000, PAGE_READWRITE | PAGE_GUARD, &old);
  const uint64_t a = reinterpret_cast<uint64_t>(p);
  const bool good = TouchReadable(a, a + 0xfff) && !TouchReadable(a + 0x800, a + 0x1000) &&
                    !TouchReadable(a + 0x2000, a + 0x2001) && !TouchReadable(a + 0x2000, a + 0x2001);
  VirtualFree(p, 0, MEM_RELEASE);
  fprintf(stderr, "[boot] guarded memory reads: %s\n", good ? "ok" : "WRONG ANSWER");
}
#endif

#if defined(ARC_HAVE_SDL2)
namespace {

using GLuint = unsigned;
using GLint = int;
using GLsizei = int;
using GLenum = unsigned;
using GLchar = char;

constexpr GLenum kCompileStatus = 0x8B81;
constexpr GLenum kLinkStatus = 0x8B82;
constexpr GLenum kInfoLogLength = 0x8B84;

void* Real(const char* name) { return SDL_GL_GetProcAddress(name); }

// GLSL ES 1.00 into GLSL 1.20, which is what a 2.1 context accepts.
//
// Only two things actually differ for shaders of this vintage: the version
// line, and precision. `precision mediump float;` is a statement desktop GLSL
// has no grammar for, and `lowp`/`mediump`/`highp` appear inline on
// declarations -- so the statements are dropped and the qualifiers defined
// away. Everything else (attribute, varying, texture2D, gl_FragColor) means
// the same in both.
std::string ToDesktopGlsl(const std::string& in) {
  std::string out =
      "#version 120\n#define lowp\n#define mediump\n#define highp\n";
  size_t i = 0;
  while (i < in.size()) {
    size_t end = in.find('\n', i);
    if (end == std::string::npos) end = in.size();
    const std::string line = in.substr(i, end - i);
    size_t first = line.find_first_not_of(" \t\r");
    const bool version =
        first != std::string::npos && line.compare(first, 8, "#version") == 0;
    const bool precision =
        first != std::string::npos && line.compare(first, 9, "precision") == 0;
    // Both are replaced by a blank line rather than deleted, so a compiler
    // error still names the line the author would find in the file.
    out += (version || precision) ? "" : line;
    out += '\n';
    i = end + 1;
  }
  return out;
}

std::string InfoLog(GLuint object, bool is_program) {
  auto get_iv = reinterpret_cast<void (*)(GLuint, GLenum, GLint*)>(
      Real(is_program ? "glGetProgramiv" : "glGetShaderiv"));
  auto get_log = reinterpret_cast<void (*)(GLuint, GLsizei, GLsizei*, GLchar*)>(
      Real(is_program ? "glGetProgramInfoLog" : "glGetShaderInfoLog"));
  if (!get_iv || !get_log) return {};
  GLint n = 0;
  get_iv(object, kInfoLogLength, &n);
  if (n <= 1) return {};
  std::string log(static_cast<size_t>(n), '\0');
  GLsizei written = 0;
  get_log(object, n, &written, &log[0]);
  log.resize(static_cast<size_t>(written));
  return log;
}

void ShaderSource(GLuint shader, GLsizei count, const GLchar* const* strings,
                  const GLint* lengths) {
  std::string joined;
  for (GLsizei i = 0; i < count; ++i) {
    if (!strings || !strings[i]) continue;
    if (lengths && lengths[i] >= 0)
      joined.append(strings[i], static_cast<size_t>(lengths[i]));
    else
      joined.append(strings[i]);
  }
  std::string translated = ToDesktopGlsl(joined);
  // Two diagnostics, off unless asked for, that split the fragment stage in
  // half. ARC_GL_FLAT=1 paints every fragment solid red: an empty frame with
  // that on means the geometry never arrives, and neither the texture nor the
  // blend state is worth looking at. ARC_GL_FLAT=tex paints the diffuse
  // texture opaque: an empty frame with *that* on means the sampler, not the
  // colour it is multiplied by.
  const char* probe = getenv("ARC_GL_FLAT");
  if (probe && translated.find("gl_FragColor") != std::string::npos)
    translated = probe[0] == 't'
                     ? "#version 120\n"
                       "varying vec2 v_texCoord;\n"
                       "uniform sampler2D diffuseTexture;\n"
                       "void main(){gl_FragColor="
                       "vec4(texture2D(diffuseTexture,v_texCoord).rgb,1.);}\n"
                     : "#version 120\n"
                       "void main(){gl_FragColor=vec4(1.,0.,0.,1.);}\n";
  if (getenv("ARC_TRACE_SHADERS"))
    fprintf(stderr, "[shader %u]\n%s\n", shader, translated.c_str());
  const char* p = translated.c_str();
  const GLint n = static_cast<GLint>(translated.size());
  static auto real = reinterpret_cast<void (*)(GLuint, GLsizei, const GLchar* const*,
                                        const GLint*)>(Real("glShaderSource"));
  if (real) real(shader, 1, &p, &n);
}

void CompileShader(GLuint shader) {
  static auto real = reinterpret_cast<void (*)(GLuint)>(Real("glCompileShader"));
  if (real) real(shader);
  auto get_iv =
      reinterpret_cast<void (*)(GLuint, GLenum, GLint*)>(Real("glGetShaderiv"));
  GLint ok = 1;
  if (get_iv) get_iv(shader, kCompileStatus, &ok);
  if (!ok)
    fprintf(stderr, "shader %u failed to compile:\n%s\n", shader,
            InfoLog(shader, false).c_str());
}

void ForgetProgram(GLuint program);
void LinkProgram(GLuint program) {
  static auto real = reinterpret_cast<void (*)(GLuint)>(Real("glLinkProgram"));
  if (real) real(program);
  ForgetProgram(program);  // its active attributes may have changed (VertexStateOk)
  auto get_iv = reinterpret_cast<void (*)(GLuint, GLenum, GLint*)>(
      Real("glGetProgramiv"));
  GLint ok = 1;
  if (get_iv) get_iv(program, kLinkStatus, &ok);
  if (!ok)
    fprintf(stderr, "program %u failed to link:\n%s\n", program,
            InfoLog(program, true).c_str());
}

// A draw that the driver rejects still counts as a draw everywhere else: the
// call returns, the frame completes, and the screen stays the colour of the
// clear. glGetError is the only place that difference is visible, so the first
// few are reported rather than left to be inferred from an empty window.
// A draw whose indices are an offset, with nothing for them to be an offset
// into.
//
// `indices` means two different things depending on GL state: a pointer into
// client memory when no element array buffer is bound, and a byte offset into
// the bound buffer when one is. The engine binds a buffer and passes an
// offset -- 0xc, say -- so if the binding is not there when the draw arrives
// the driver reads address 0xc and takes the process with it. That is a fault
// inside the driver, attributed to it, with nothing to say the engine's own
// state was the problem.
//
// The draw cannot be issued either way. Skipping it costs one draw call;
// issuing it costs the run.
//
// ponytail: skips rather than fixing whatever loses the binding. The report
// says how many, because a frame that skips half its draws is a frame worth
// looking at rather than a frame that rendered.
// The last transform handed to the shader, kept so a draw can name it.
float g_last_matrix[16];
extern float g_last_uniform4[4];

// Which texture the draws are actually using.
//
// A sprite that covers the screen is either drawn too many times or drawn with
// the wrong picture, and those look identical from outside. Counting draws per
// texture separates them: one texture with tens of thousands of draws against
// a handful each for everything else is not a sprite that is too big, it is a
// sprite that is being drawn everywhere. Dumping that texture says which
// picture it is, which is the part no amount of reasoning about the save file
// will tell you.
//
// ARC_GL_CENSUS=<n> reports after n frames and dumps the busiest texture next
// to the report, as a PPM.
struct TexFacts {
  int width = 0;
  int height = 0;
  long draws = 0;
};
std::map<unsigned, TexFacts> g_textures;
std::mutex g_texture_lock;

int CensusAfter() {
  static const int after = [] {
    const char* n = getenv("ARC_GL_CENSUS");
    return n ? atoi(n) : 0;
  }();
  return after;
}

unsigned BoundTexture() {
  auto get_int = reinterpret_cast<void (*)(GLenum, GLint*)>(
      Real("glGetIntegerv"));
  if (!get_int) return 0;
  GLint id = 0;
  get_int(0x8069 /* GL_TEXTURE_BINDING_2D */, &id);
  return static_cast<unsigned>(id);
}

// Leave out every draw that uses a named texture, so that what disappears
// says what that texture was drawing. ARC_GL_SKIP_TEX=<id>[,<id>...].
bool TextureIsSkipped(unsigned id) {
  static const char* const list = getenv("ARC_GL_SKIP_TEX");
  if (!list || !*list || !id) return false;
  for (const char* p = list; *p;) {
    if (static_cast<unsigned>(strtoul(p, nullptr, 10)) == id) return true;
    const char* comma = strchr(p, ',');
    if (!comma) break;
    p = comma + 1;
  }
  return false;
}

// One frame's draws, in order, with the state that decides what covers what.
//
// A layer that should be behind everything and is in front of it looks exactly
// like a layer drawn too many times, until you see where in the frame it goes.
// ARC_GL_TRACE_FRAME=<n> logs frame n: the order, the texture, and whether
// depth testing and writing were on -- which is what separates "drawn last" 
// from "drawn first and not covered".
int TraceFrame() {
  static const int which = [] {
    const char* n = getenv("ARC_GL_TRACE_FRAME");
    return n ? atoi(n) : 0;
  }();
  return which;
}

int g_frame = 0;

void TraceThisDraw(unsigned texture, int count) {
  // The host's frame number (local, 2026-11-30): g_frame counts glClear calls, which do not match the frames
  // every other log line names.
  if (!TraceFrame() || arc::ShimFrameNumber() != TraceFrame()) return;
  auto is_on = reinterpret_cast<unsigned char (*)(GLenum)>(Real("glIsEnabled"));
  auto get_int = reinterpret_cast<void (*)(GLenum, GLint*)>(
      Real("glGetIntegerv"));
  static int n = 0;
  GLint mask = -1, func = -1, src = -1, dst = -1, prog = -1;
  if (get_int) {
    get_int(0x0B72 /* GL_DEPTH_WRITEMASK */, &mask);
    get_int(0x0B74 /* GL_DEPTH_FUNC */, &func);
    // How the sprite is combined with what is already there. A layer that is
    // meant to darken the ground and a layer that is meant to paint over it
    // differ only here, and getting it wrong turns a soft shadow into an
    // opaque shape.
    get_int(0x80C9 /* GL_BLEND_SRC_RGB */, &src);
    get_int(0x80C8 /* GL_BLEND_DST_RGB */, &dst);
    get_int(0x8B8D /* GL_CURRENT_PROGRAM */, &prog);
  }
  fprintf(stderr, "[gl]   matrix % .3f % .3f % .3f % .3f | % .3f % .3f"
                  " % .3f % .3f\n",
          g_last_matrix[0], g_last_matrix[1], g_last_matrix[2],
          g_last_matrix[3], g_last_matrix[12], g_last_matrix[13],
          g_last_matrix[14], g_last_matrix[15]);
  fprintf(stderr,
          "[gl] frame %d draw %-5d texture %-4u indices %-6d prog %-3d"
          " diffuse %.3f %.3f %.3f %.3f"
          " depth=%s write=%d func=%#x blend=%s src=%#x dst=%#x\n",
          g_frame, n++, texture, count, prog, g_last_uniform4[0],
          g_last_uniform4[1], g_last_uniform4[2], g_last_uniform4[3],
          is_on && is_on(0x0B71 /* GL_DEPTH_TEST */) ? "on" : "off", mask, func,
          is_on && is_on(0x0BE2 /* GL_BLEND */) ? "on" : "off", src, dst);
  // Where the draw lands (local, 2026-12-01): a frame whose draws all leave no pixel is either drawing into
  // another framebuffer or clipped away, and these four say which.
  GLint fbo = -1, vp[4] = {0, 0, 0, 0}, sc[4] = {0, 0, 0, 0};
  GLint cmask[4] = {-1, -1, -1, -1};
  if (get_int) {
    get_int(0x8CA6 /* GL_FRAMEBUFFER_BINDING */, &fbo);
    get_int(0x0BA2 /* GL_VIEWPORT */, vp);
    get_int(0x0C10 /* GL_SCISSOR_BOX */, sc);
    get_int(0x0C23 /* GL_COLOR_WRITEMASK */, cmask);
  }
  fprintf(stderr, "[gl]   fbo %d viewport %d %d %d %d scissor=%s %d %d %d %d colormask %d%d%d%d\n", fbo, vp[0],
          vp[1], vp[2], vp[3], is_on && is_on(0x0C11 /* GL_SCISSOR_TEST */) ? "on" : "off", sc[0], sc[1], sc[2],
          sc[3], cmask[0], cmask[1], cmask[2], cmask[3]);
}

// Which guest code issued a draw. The census says which texture a layer uses
// and the trace says where in the frame it goes; neither says who asked for
// it. The frame ring does -- it holds the guest functions entered, most
// recent first, so reading it at the moment of a draw names the caller.
// ARC_GL_WHO=<texture> prints it once for that texture.
void WhoDrew(unsigned texture) {
  static const char* const want = getenv("ARC_GL_WHO");
  if (!want) return;
  if (texture != static_cast<unsigned>(atoi(want))) return;
  static bool said = false;
  if (said) return;
  said = true;
  fprintf(stderr, "[gl] texture %u is drawn from, most recent first:\n",
          texture);
  const size_t n = arc_frame_count();
  for (size_t i = 0; i < n && i < 24; ++i)
    fprintf(stderr, "[gl]   %#llx\n",
            static_cast<unsigned long long>(arc_frame_at(i)));
#if defined(_WIN32)
  // The call chain itself (local, 2026-11-30): lifted functions are host functions, so the host stack at the
  // draw is the guest call chain. tools\logsum.py LOG --stacks names each arc_boot.exe frame.
  void* frames[48];
  const USHORT got = RtlCaptureStackBackTrace(0, 48, frames, nullptr);
  const uint64_t exe = reinterpret_cast<uint64_t>(GetModuleHandleA(nullptr));
  fprintf(stderr, "[gl] call chain of that draw:\n");
  for (USHORT i = 0; i < got; ++i) {
    const uint64_t pc = reinterpret_cast<uint64_t>(frames[i]);
    if (pc >= exe && pc < exe + 0x10000000)
      fprintf(stderr, "      host arc_boot.exe         +%#llx\n", static_cast<unsigned long long>(pc - exe));
  }
#endif
}

// The geometry a draw is about to use, read back through its own indices.
//
// Everything else about this layer has checked out -- the sprite, its alpha,
// the shader, the blend mode, the transform -- which leaves two possibilities
// that look identical on screen: the quads are in the wrong places, or they
// are in the right places and should not have been emitted at all. The
// positions tell them apart, but only if they are the positions this draw
// actually selects: reading the front of the buffer answers about whatever
// was packed there first, which is a different question.
//
// ARC_GL_VERTS=<texture> prints the first quad of the first two draws.
void ShowVertices(unsigned texture, GLsizei count, GLenum type,
                  const void* indices) {
  static const char* const want = getenv("ARC_GL_VERTS");
  if (!want || texture != static_cast<unsigned>(atoi(want))) return;
  // One line per draw rather than one per vertex: the layout of a layer over
  // the map is the thing in question, and that is a map of first vertices.
  static const bool spread = getenv("ARC_GL_SPREAD") != nullptr;
  static int left = spread ? 3 : 2;
  if (left <= 0 || count < 3) return;
  auto get_attr = reinterpret_cast<void (*)(GLuint, GLenum, GLint*)>(
      Real("glGetVertexAttribiv"));
  auto get_attr_ptr = reinterpret_cast<void (*)(GLuint, GLenum, void**)>(
      Real("glGetVertexAttribPointerv"));
  auto get_sub = reinterpret_cast<void (*)(GLenum, intptr_t, intptr_t, void*)>(
      Real("glGetBufferSubData"));
  auto get_int = reinterpret_cast<void (*)(GLenum, GLint*)>(
      Real("glGetIntegerv"));
  if (!get_attr || !get_attr_ptr || !get_sub || !get_int) return;
  --left;

  // Which host attribute holds the position is not obvious: the shim shifts
  // the guest's attribute numbers up by one for desktop GL, so guest 1 is
  // host 2. Rather than assume, every enabled attribute is printed and the
  // one carrying world coordinates identifies itself.
  GLint ibuf = 0;
  get_int(0x8895 /* ELEMENT_ARRAY_BUFFER_BINDING */, &ibuf);
  struct Attr { GLint size, stride, buf; void* base; };
  Attr attrs[8] = {};
  for (int a = 0; a < 8; ++a) {
    GLint on = 0;
    get_attr(static_cast<GLuint>(a), 0x8622 /* ARRAY_ENABLED */, &on);
    if (!on) continue;
    get_attr(static_cast<GLuint>(a), 0x8623, &attrs[a].size);
    get_attr(static_cast<GLuint>(a), 0x8624, &attrs[a].stride);
    get_attr(static_cast<GLuint>(a), 0x889F, &attrs[a].buf);
    get_attr_ptr(static_cast<GLuint>(a), 0x8645, &attrs[a].base);
  }
  GLint size = attrs[1].size, stride = attrs[1].stride, vbuf = attrs[1].buf;
  void* base = attrs[1].base;
  const int wide = type == 0x1405 ? 4 : (type == 0x1403 ? 2 : 1);

  // The indices, from the bound element buffer or from client memory.
  // In spread mode, one vertex per quad across the whole draw: the shape of
  // the layer -- a grid at the land pitch, or a scatter -- is the thing in
  // question, and one sample per batch cannot show it.
  const int take = spread ? count : (count < 6 ? count : 6);
  std::vector<unsigned char> idx(static_cast<size_t>(take) * wide, 0);
  if (ibuf)
    get_sub(0x8893 /* GL_ELEMENT_ARRAY_BUFFER */,
            reinterpret_cast<intptr_t>(indices),
            static_cast<intptr_t>(idx.size()), idx.data());
  else if (indices)
    memcpy(idx.data(), indices, idx.size());
  else
    return;

  if (!spread)
    fprintf(stderr,
            "[gl] texture %u: size=%d stride=%d vbuf=%d ibuf=%d count=%d\n",
            texture, size, stride, vbuf, ibuf, count);
  for (int k = 0; k < take; k += (spread ? 6 : 1)) {
    unsigned long v = 0;
    if (wide == 4) { unsigned t; memcpy(&t, idx.data() + k * 4, 4); v = t; }
    else if (wide == 2) { unsigned short t; memcpy(&t, idx.data() + k * 2, 2); v = t; }
    else v = idx[k];
    float xyz[4] = {0, 0, 0, 0};
    const size_t at = static_cast<size_t>(v) * static_cast<size_t>(stride);
    const size_t n = sizeof(float) * (size > 4 ? 4 : size);
    if (vbuf) {
      get_sub(0x8892 /* GL_ARRAY_BUFFER */,
              static_cast<intptr_t>(reinterpret_cast<uintptr_t>(base) + at),
              static_cast<intptr_t>(n), xyz);
    } else if (base) {
      memcpy(xyz, static_cast<const unsigned char*>(base) + at, n);
    }
    (void)xyz;
    if (spread) {
      float f[4] = {0, 0, 0, 0};
      const size_t off = static_cast<size_t>(v) *
                         static_cast<size_t>(attrs[0].stride);
      if (attrs[0].buf)
        get_sub(0x8892,
                static_cast<intptr_t>(
                    reinterpret_cast<uintptr_t>(attrs[0].base) + off),
                static_cast<intptr_t>(12), f);
      else if (attrs[0].base)
        memcpy(f, static_cast<const unsigned char*>(attrs[0].base) + off, 12);
      // The uv as well as the position, and the offset the indices start
      // at: five draws that share an origin are either the same geometry
      // drawn five times or five different sprites on it, and only the uv
      // and the index offset tell them apart.
      float uv[2] = {0, 0};
      if (attrs[1].stride) {
        const size_t uoff = static_cast<size_t>(v) *
                            static_cast<size_t>(attrs[1].stride);
        if (attrs[1].buf)
          get_sub(0x8892,
                  static_cast<intptr_t>(
                      reinterpret_cast<uintptr_t>(attrs[1].base) + uoff),
                  static_cast<intptr_t>(8), uv);
        else if (attrs[1].base)
          memcpy(uv, static_cast<const unsigned char*>(attrs[1].base) + uoff, 8);
      }
      // And the per-vertex colour, read as bytes. It is almost always
      // GL_UNSIGNED_BYTE and reading it as floats gives nonsense -- which is
      // what hid the alpha, the one number that decides whether drawing the
      // same batch several times is harmless or turns a decal opaque.
      unsigned char col[4] = {0, 0, 0, 0};
      if (attrs[2].stride) {
        const size_t coff = static_cast<size_t>(v) *
                            static_cast<size_t>(attrs[2].stride);
        if (attrs[2].buf)
          get_sub(0x8892,
                  static_cast<intptr_t>(
                      reinterpret_cast<uintptr_t>(attrs[2].base) + coff),
                  static_cast<intptr_t>(4), col);
        else if (attrs[2].base)
          memcpy(col, static_cast<const unsigned char*>(attrs[2].base) + coff, 4);
      }
      fprintf(stderr,
              "[spread] %d % .1f % .1f uv % .4f % .4f rgba %3d %3d %3d %3d"
              " vbuf %d at %llu\n",
              count, f[0], f[1], uv[0], uv[1], col[0], col[1], col[2], col[3],
              attrs[0].buf,
              static_cast<unsigned long long>(
                  reinterpret_cast<uintptr_t>(indices)));
      continue;
    }
    fprintf(stderr, "[gl]   index %-6lu\n", v);
    for (int a = 0; a < 8; ++a) {
      if (!attrs[a].stride) continue;
      float f[4] = {0, 0, 0, 0};
      const size_t off = static_cast<size_t>(v) *
                         static_cast<size_t>(attrs[a].stride);
      const size_t nbytes = sizeof(float) *
                            (attrs[a].size > 4 ? 4 : attrs[a].size);
      if (attrs[a].buf)
        get_sub(0x8892,
                static_cast<intptr_t>(
                    reinterpret_cast<uintptr_t>(attrs[a].base) + off),
                static_cast<intptr_t>(nbytes), f);
      else if (attrs[a].base)
        memcpy(f, static_cast<const unsigned char*>(attrs[a].base) + off,
               nbytes);
      fprintf(stderr, "[gl]     attr %d size %d:  % .3f % .3f % .3f % .3f\n",
              a, attrs[a].size, f[0], f[1], f[2], f[3]);
    }
  }
}

// ARC_GL_PERFRAME=N (local, 2026-11-30): every N frames, print how many glDrawElements calls the last N
// frames made, so "when do the draws stop" can be read off one run.
std::atomic<long> g_draws_since{0};
std::atomic<long long> g_indices_since{0};
int PerFrameEvery() {
  static const int n = [] {
    const char* v = getenv("ARC_GL_PERFRAME");
    return v ? atoi(v) : 0;
  }();
  return n;
}

void NoteDraw() {
  ++g_draws_since;
  if (!CensusAfter()) return;
  const unsigned id = BoundTexture();
  std::lock_guard<std::mutex> held(g_texture_lock);
  ++g_textures[id].draws;
}

void NoteTexture(int w, int h) {
  if (!CensusAfter()) return;
  const unsigned id = BoundTexture();
  std::lock_guard<std::mutex> held(g_texture_lock);
  TexFacts& f = g_textures[id];
  if (w > f.width) f.width = w;
  if (h > f.height) f.height = h;
}

void DumpTexture(unsigned id, int w, int h) {
  auto bind = reinterpret_cast<void (*)(GLenum, unsigned)>(
      Real("glBindTexture"));
  auto get_image = reinterpret_cast<void (*)(GLenum, GLint, GLenum, GLenum,
                                             void*)>(Real("glGetTexImage"));
  if (!bind || !get_image || w <= 0 || h <= 0) {
    fprintf(stderr, "[gl] cannot read texture %u back\n", id);
    return;
  }
  const unsigned was = BoundTexture();
  std::vector<unsigned char> rgba(static_cast<size_t>(w) * h * 4, 0);
  bind(0x0DE1 /* GL_TEXTURE_2D */, id);
  get_image(0x0DE1, 0, 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */,
            rgba.data());
  bind(0x0DE1, was);
  char path[256];
  snprintf(path, sizeof path, "arc_texture_%u.ppm", id);
  FILE* out = fopen(path, "wb");
  if (!out) return;
  fprintf(out, "P6\n%d %d\n255\n", w, h);
  // Flattened onto white, because the interesting part of a sprite sheet is
  // its shapes and those are invisible against an unpainted alpha channel.
  for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
    const unsigned a = rgba[i + 3];
    for (int k = 0; k < 3; ++k) {
      const unsigned v = (rgba[i + k] * a + 255u * (255u - a)) / 255u;
      fputc(static_cast<int>(v), out);
    }
  }
  fclose(out);
  // And the alpha on its own. Flattening onto white above makes a sprite
  // legible but hides the channel that decides whether it is a soft decal or
  // an opaque shape -- which is exactly the question when a layer is visible
  // and should not be.
  snprintf(path, sizeof path, "arc_texture_%u_alpha.ppm", id);
  if (FILE* a = fopen(path, "wb")) {
    fprintf(a, "P6\n%d %d\n255\n", w, h);
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
      const int v = rgba[i + 3];
      fputc(v, a); fputc(v, a); fputc(v, a);
    }
    fclose(a);
  }
  fprintf(stderr, "[gl] wrote %s (%dx%d) and its alpha\n", path, w, h);
}

void ReportCensus() {
  std::vector<std::pair<unsigned, TexFacts>> all;
  {
    std::lock_guard<std::mutex> held(g_texture_lock);
    all.assign(g_textures.begin(), g_textures.end());
  }
  std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) {
    return a.second.draws > b.second.draws;
  });
  fprintf(stderr, "[gl] draws per texture, busiest first:\n");
  for (size_t i = 0; i < all.size() && i < 10; ++i)
    fprintf(stderr, "[gl]   texture %-4u %5dx%-5d %ld draws\n", all[i].first,
            all[i].second.width, all[i].second.height, all[i].second.draws);
  // The busiest few, not just the busiest: an atlas the whole scene shares
  // will always top the list, and the one that answers the question is
  // usually the small texture just below it with an implausible count.
  for (size_t i = 0; i < all.size() && i < 4; ++i)
    if (all[i].first)
      DumpTexture(all[i].first, all[i].second.width, all[i].second.height);
}

void SkipNote(const char* why, unsigned long long at) {
  static long skipped = 0;
  ++skipped;
  if (skipped <= 3 || skipped % 1000 == 0)
    fprintf(stderr, "[gl] skipped a draw: %s (%#llx) (%ld so far)\n", why,
            at, skipped);
}

// --- streaming client-side arrays (local, 2026-11-30), ARC_GL_STREAM=1 -------------------------------------
//
// The engine draws ~300 times a frame straight from its own memory: attribute pointers and index pointers with
// no buffer bound. The NVIDIA driver copies each draw's data into a private pool -- a 1 GB reservation inside
// nvoglv64.dll that grew ~100 MB a minute for as long as the game ran (measured: texture and buffer traffic
// were flat; the region's only code pointers were into nvoglv64). Here the data is copied into two streaming
// buffers of our own instead (filled front to back, orphaned with glBufferData(NULL) when full), the draw is
// issued from them, and the engine's client pointers and bindings are put back afterwards so its view of the
// state never changes.
struct ClientAttrib {
  bool enabled = false;
  bool client = false;
  GLint size = 0;
  GLenum type = 0;
  unsigned char norm = 0;
  GLsizei stride = 0;
  const void* ptr = nullptr;
  GLuint buffer = 0;  // the array buffer bound when the pointer was set (0 = client memory)
};
ClientAttrib g_attr[16];  // by the real (shifted) index
GLuint g_bound_array = 0;
GLuint g_bound_element = 0;
std::atomic<long long> g_streamed{0}, g_streamed_bytes{0};

bool StreamOn() {
  static const bool on = [] {
    const char* s = getenv("ARC_GL_STREAM");
    return s && *s && *s != '0';
  }();
  return on;
}

int TypeBytes(GLenum t) {
  switch (t) {
    case 0x1400: case 0x1401: return 1;  // BYTE, UNSIGNED_BYTE
    case 0x1402: case 0x1403: return 2;  // SHORT, UNSIGNED_SHORT
    default: return 4;                   // INT, UNSIGNED_INT, FLOAT, FIXED
  }
}

struct StreamBuf {
  GLuint id = 0;
  size_t off = 0;
};
StreamBuf g_vstream, g_istream;
constexpr size_t kStreamSize = 16u << 20;

using BindBufferFn = void (*)(GLenum, GLuint);
using BufferDataFn = void (*)(GLenum, intptr_t, const void*, GLenum);
using BufferSubDataFn = void (*)(GLenum, intptr_t, intptr_t, const void*);
using AttribPointerFn = void (*)(GLuint, GLint, GLenum, unsigned char, GLsizei, const void*);

BindBufferFn RealBindBuffer() {
  static auto f = reinterpret_cast<BindBufferFn>(Real("glBindBuffer"));
  return f;
}
AttribPointerFn RealAttribPointer() {
  static auto f = reinterpret_cast<AttribPointerFn>(Real("glVertexAttribPointer"));
  return f;
}

// Copies n bytes into the stream on target (left bound) and returns the offset, or SIZE_MAX if it cannot.
size_t StreamPut(StreamBuf& s, GLenum target, const void* data, size_t n) {
  static auto gen = reinterpret_cast<void (*)(GLsizei, GLuint*)>(Real("glGenBuffers"));
  static auto data_fn = reinterpret_cast<BufferDataFn>(Real("glBufferData"));
  static auto sub_fn = reinterpret_cast<BufferSubDataFn>(Real("glBufferSubData"));
  if (!gen || !data_fn || !sub_fn || n == 0 || n > kStreamSize) return SIZE_MAX;
  const size_t want = (n + 15) & ~size_t{15};
  if (!s.id) {
    gen(1, &s.id);
    RealBindBuffer()(target, s.id);
    data_fn(target, kStreamSize, nullptr, 0x88E0 /* STREAM_DRAW */);
  } else {
    RealBindBuffer()(target, s.id);
  }
  if (s.off + want > kStreamSize) {
    data_fn(target, kStreamSize, nullptr, 0x88E0);  // orphan: the driver keeps the old storage until drawn
    s.off = 0;
  }
  sub_fn(target, static_cast<intptr_t>(s.off), static_cast<intptr_t>(n), data);
  const size_t at = s.off;
  s.off += want;
  return at;
}

// The Squidport water flicker (2026-12-04, Nick: water under the Squidport flickers while the task list
// scrolls; runs sq5 to sqc): when a scroll ends the game deletes a vertex buffer while an enabled attribute still
// reads from it (attribute 1, offset 0xc) and then draws the Squidport's water layer without setting the attribute
// again. Desktop GL detaches the attribute on delete, so its pointer became offset 0xc, and that draw was skipped
// for a frame (the pale water under the layer showed). A phone driver keeps a deleted buffer's storage while an
// attribute is attached to it, so the draw reads the old data. Here the same: a buffer still read by an attribute
// is not deleted until no attribute reads from it (DeleteBuffers, VertexAttribPointer). ARC_GL_KEEP_ATTACHED=0
// goes back to deleting at once.
bool KeepAttachedOn() {
  static const bool on = [] {
    const char* s = getenv("ARC_GL_KEEP_ATTACHED");
    return !(s && *s == '0');
  }();
  return on;
}
std::vector<GLuint> g_deferred_delete;  // buffers the game deleted that an attribute still reads from

// The Home Whale pop-out (2026-12-04, runs popd1 to popd9): one mesh the town draws at start has no vertices (size 0,
// so no vertex buffer; its draw 0x1455a90 binds buffer 0) and sets attribute 3 (colour, offset 0xc) with no buffer
// bound. The game's colourless meshes never set attribute 3 again and leave it enabled (the GL cache at [0x1b00bf8]
// +0x92), so from then on about 20 building draws a frame had an enabled attribute at offset 0xc with no buffer, and
// every one was skipped: the missing buildings at the top of the town. Their shaders do not read attribute 3, and a
// phone driver fetches only the attributes the program reads. So such an attribute is now a reason to skip the draw
// only if the current program reads it; otherwise it is switched off for that draw (desktop GL may still fetch an
// enabled client array) and switched back on afterwards. ARC_GL_UNUSED_ATTRIB=skip goes back to skipping.
std::map<GLuint, uint32_t> g_program_reads;  // program -> the attribute locations it reads (bit per real index)
uint32_t g_off_for_draw = 0;                 // attributes switched off for the current draw

void ForgetProgram(GLuint program) { g_program_reads.erase(program); }

uint32_t ProgramReads() {
  static auto get_int = reinterpret_cast<void (*)(GLenum, GLint*)>(Real("glGetIntegerv"));
  static auto get_iv = reinterpret_cast<void (*)(GLuint, GLenum, GLint*)>(Real("glGetProgramiv"));
  static auto active = reinterpret_cast<void (*)(GLuint, GLuint, GLsizei, GLsizei*, GLint*, GLenum*, char*)>(
      Real("glGetActiveAttrib"));
  static auto location = reinterpret_cast<GLint (*)(GLuint, const char*)>(Real("glGetAttribLocation"));
  if (!get_int || !get_iv || !active || !location) return ~0u;
  GLint program = 0;
  get_int(0x8B8D /* CURRENT_PROGRAM */, &program);
  if (program <= 0) return ~0u;
  const auto found = g_program_reads.find(static_cast<GLuint>(program));
  if (found != g_program_reads.end()) return found->second;
  GLint count = 0;
  get_iv(static_cast<GLuint>(program), 0x8B89 /* ACTIVE_ATTRIBUTES */, &count);
  uint32_t mask = 0;
  for (GLint k = 0; k < count; ++k) {
    char name[128] = {};
    GLsizei len = 0;
    GLint size = 0;
    GLenum type = 0;
    active(static_cast<GLuint>(program), static_cast<GLuint>(k), sizeof(name), &len, &size, &type, name);
    const GLint at = location(static_cast<GLuint>(program), name);
    for (GLint s = 0; at >= 0 && s < (size > 0 ? size : 1) && at + s < 32; ++s) mask |= 1u << (at + s);
  }
  g_program_reads[static_cast<GLuint>(program)] = mask;
  return mask;
}

void RestoreOffForDraw() {
  if (!g_off_for_draw) return;
  static auto enable = reinterpret_cast<void (*)(GLuint)>(Real("glEnableVertexAttribArray"));
  for (GLuint i = 0; i < 16; ++i)
    if (g_off_for_draw & (1u << i)) {
      g_attr[i].enabled = true;
      if (enable) enable(i);
    }
  g_off_for_draw = 0;
}

bool GlDiagnostics() {
  static const bool on = getenv("ARC_GL_SKIP_TEX") || getenv("ARC_GL_TRACE_FRAME") || getenv("ARC_GL_WHO") ||
                         getenv("ARC_GL_VERTS") || getenv("ARC_GL_CENSUS");
  return on;
}

// True if the draw was issued from the streams.
bool DrawStreamed(GLenum mode, GLsizei count, GLenum type, const void* indices,
                  void (*real_draw)(GLenum, GLsizei, GLenum, const void*)) {
  if (!StreamOn() || g_bound_element != 0 || !indices || count <= 0 || !real_draw) return false;
  bool any = false;
  for (const ClientAttrib& a : g_attr) any |= a.enabled && a.client && a.ptr;
  if (!any) return false;
  const int ib = TypeBytes(type);
  unsigned max_index = 0;
  if (type == 0x1401) {
    const auto* p = static_cast<const uint8_t*>(indices);
    for (GLsizei i = 0; i < count; ++i) max_index = p[i] > max_index ? p[i] : max_index;
  } else if (type == 0x1403) {
    const auto* p = static_cast<const uint16_t*>(indices);
    for (GLsizei i = 0; i < count; ++i) max_index = p[i] > max_index ? p[i] : max_index;
  } else if (type == 0x1405) {
    const auto* p = static_cast<const uint32_t*>(indices);
    for (GLsizei i = 0; i < count; ++i) max_index = p[i] > max_index ? p[i] : max_index;
  } else {
    return false;
  }
  AttribPointerFn set = RealAttribPointer();
  if (!set) return false;
  bool streamed[16] = {};
  size_t total = 0;
  for (GLuint i = 0; i < 16; ++i) {
    const ClientAttrib& a = g_attr[i];
    if (!(a.enabled && a.client && a.ptr)) continue;
    const size_t elem = static_cast<size_t>(a.size) * TypeBytes(a.type);
    const size_t step = a.stride ? static_cast<size_t>(a.stride) : elem;
    const size_t bytes = step * max_index + elem;
    const size_t at = StreamPut(g_vstream, 0x8892, a.ptr, bytes);
    if (at == SIZE_MAX) break;
    set(i, a.size, a.type, a.norm, a.stride, reinterpret_cast<const void*>(at));
    streamed[i] = true;
    total += bytes;
  }
  const size_t iat = StreamPut(g_istream, 0x8893, indices, static_cast<size_t>(count) * ib);
  if (iat != SIZE_MAX) {
    real_draw(mode, count, type, reinterpret_cast<const void*>(iat));
    g_streamed.fetch_add(1, std::memory_order_relaxed);
    g_streamed_bytes.fetch_add(static_cast<long long>(total + static_cast<size_t>(count) * ib),
                               std::memory_order_relaxed);
  }
  // Put the engine's state back: client pointers (set with no array buffer bound), then its own bindings.
  RealBindBuffer()(0x8892, 0);
  for (GLuint i = 0; i < 16; ++i)
    if (streamed[i]) set(i, g_attr[i].size, g_attr[i].type, g_attr[i].norm, g_attr[i].stride, g_attr[i].ptr);
  RealBindBuffer()(0x8892, g_bound_array);
  RealBindBuffer()(0x8893, g_bound_element);
  if (iat == SIZE_MAX) return false;  // the real call below draws it the old way
  return true;
}

void BindBuffer(GLenum target, GLuint id) {
  if (target == 0x8892) g_bound_array = id;
  if (target == 0x8893) g_bound_element = id;
  if (auto f = RealBindBuffer()) f(target, id);
}

// --- The vertex-state check (2026-12-04): one rule for every draw, from both draw entry points ----------------
//
// An enabled attribute must have a source the driver can read: a buffer (kept alive while an attribute reads from
// it, see KeepAttachedOn), or client memory that is readable up to the highest vertex the draw uses. An attribute
// whose source fails that is
//   - switched off for this draw and back on afterwards, if the current program does not read it (a phone driver
//     fetches only what the program reads; desktop GL may fetch every enabled client array);
//   - a reason to skip the draw, if the program reads it.
// A client pointer below 0x10000, null included, is an offset left without its buffer, not memory. An index
// pointer like that with no element buffer bound skips the draw too.
//
// This replaces three separate checks (the offset with no buffer, the read past readable memory, the unused
// attribute) and closes their gaps: glDrawArrays had no check at all, a null pointer was exempt, and client
// attributes were not checked when the indices came from a buffer (the shim now keeps a copy of every element
// buffer's contents so the highest index is known).
//
// History of the cases, each in CODE-MAP: the Home Whale pop-out (an empty mesh leaves attribute 3 enabled at
// offset 0xc with no buffer; about 20 building draws a frame were skipped until unread attributes were switched off
// instead); the sprite batch flushed by 0x143c6c8 whose colour array runs 2 to 5 KB past its allocation into a
// no-access page (still skipped; who queues it is not known); the Daily Challenges "Go to" crash in nvoglv64.dll.
// Switches: ARC_GL_UNUSED_ATTRIB=skip skips instead of switching off; ARC_GL_CHECK_CLIENT=0 does not test whether
// client memory is readable.
struct DrawCheckStats {
  long draws = 0, arrays = 0;
  long skipped_index = 0, skipped_offset = 0, skipped_memory = 0;
  long switched_off = 0, range_unknown = 0, buffers_kept = 0;
};
DrawCheckStats g_check;
std::map<GLuint, std::vector<uint8_t>> g_element_data;  // element buffer -> a copy of its contents

void NoteElementData(intptr_t at, intptr_t size, const void* data, bool whole) {
  if (!g_bound_element || size < 0 || at < 0) return;
  std::vector<uint8_t>& v = g_element_data[g_bound_element];
  if (whole) v.assign(static_cast<size_t>(size), 0);
  if (!data || static_cast<size_t>(at) + static_cast<size_t>(size) > v.size()) return;
  memcpy(v.data() + at, data, static_cast<size_t>(size));
}

// True if every byte of first..last is committed and readable. Found by reading one byte of each 4 KB page under a
// fault guard (2026-12-16, as the mods' check in mods\game_pc.cpp): asking Windows (VirtualQuery, a system call) for
// every attribute of every draw was 3.4 percent of a large town's frame. ARC_GL_CHECK_CLIENT=query asks Windows.
#if defined(_WIN32)
bool MemoryReadableAsk(uintptr_t first, uintptr_t last) {
  for (uintptr_t at = first; at <= last;) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<const void*>(at), &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || !mbi.Protect)
      return false;
    const uintptr_t end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    if (end <= at) return false;
    at = end;
  }
  return true;
}
#endif
bool MemoryReadable(uintptr_t first, uintptr_t last) {
#if defined(_WIN32)
  static const bool ask = [] {
    const char* e = getenv("ARC_GL_CHECK_CLIENT");
    return e && strcmp(e, "query") == 0;
  }();
  return ask ? MemoryReadableAsk(first, last) : TouchReadable(first, last);
#else
  (void)first;
  (void)last;
  return true;
#endif
}

// The highest vertex an indexed draw uses. False when it cannot be known (an index type GLES2 does not have, or
// indices outside the copy of the bound element buffer).
bool HighestIndex(GLsizei count, GLenum type, const void* indices, unsigned* out) {
  const size_t ib = type == 0x1401 ? 1 : type == 0x1403 ? 2 : type == 0x1405 ? 4 : 0;
  if (!ib || count <= 0) return false;
  const uint8_t* p = static_cast<const uint8_t*>(indices);
  if (g_bound_element) {
    const auto found = g_element_data.find(g_bound_element);
    const size_t at = reinterpret_cast<uintptr_t>(indices);
    if (found == g_element_data.end() || at + ib * static_cast<size_t>(count) > found->second.size()) return false;
    p = found->second.data() + at;
  } else if (!MemoryReadable(reinterpret_cast<uintptr_t>(p),
                             reinterpret_cast<uintptr_t>(p) + ib * static_cast<size_t>(count) - 1)) {
    return false;
  }
  unsigned most = 0;
  for (GLsizei i = 0; i < count; ++i) {
    unsigned v = 0;
    if (ib == 1) v = p[i];
    else if (ib == 2) { uint16_t w; memcpy(&w, p + 2 * i, 2); v = w; }
    else { uint32_t w; memcpy(&w, p + 4 * static_cast<size_t>(i), 4); v = w; }
    if (v > most) most = v;
  }
  *out = most;
  return true;
}

void SayMemorySkip(unsigned i, const ClientAttrib& a, GLsizei count, GLenum type, const void* indices,
                   unsigned highest, uintptr_t last) {
  static int said = 0;
  if (said >= 20) {
    if ((said & (said - 1)) == 0)
      fprintf(stderr, "[gl] skipped draws reading past readable memory: %d so far\n", said);
    ++said;
    return;
  }
  unsigned tex = 0;
  static auto get_int = reinterpret_cast<void (*)(GLenum, GLint*)>(Real("glGetIntegerv"));
  if (get_int) get_int(0x8069 /* TEXTURE_BINDING_2D */, reinterpret_cast<GLint*>(&tex));
  fprintf(stderr,
          "[gl] skipped a draw reading past readable memory: attribute %u at %p, stride %d, size %d type %#x, "
          "%d vertices or indices (type %#x) up to vertex %u, last byte %#llx, texture %u\n",
          i, a.ptr, a.stride, a.size, a.type, count, type, highest, static_cast<unsigned long long>(last), tex);
  if (said++ >= 2) return;
  for (GLuint k = 0; k < 16; ++k)
    if (g_attr[k].enabled)
      fprintf(stderr, "[gl]   attribute %u: %p stride %d size %d type %#x %s\n", k, g_attr[k].ptr,
              g_attr[k].stride, g_attr[k].size, g_attr[k].type, g_attr[k].buffer ? "buffer" : "client");
  fprintf(stderr, "[gl]   indices at %p\n", indices);
  const size_t nf = arc_frame_count();
  for (size_t f = 0; f < nf && f < 12; ++f)
    fprintf(stderr, "[gl]   guest frame %#llx\n", static_cast<unsigned long long>(arc_frame_at(f)));
}

// False if the draw must be skipped. After a true answer the caller draws and then calls RestoreOffForDraw.
// indexed: glDrawElements (count, type, indices); otherwise glDrawArrays (first, count).
bool VertexStateOk(bool indexed, GLint first, GLsizei count, GLenum type, const void* indices) {
  static const bool skip_unused = [] {
    const char* s = getenv("ARC_GL_UNUSED_ATTRIB");
    return s && strcmp(s, "skip") == 0;
  }();
  static const bool check_memory = [] {
    const char* e = getenv("ARC_GL_CHECK_CLIENT");
    return !(e && *e == '0');
  }();
  ++g_check.draws;
  if (!indexed) ++g_check.arrays;
  if (indexed && g_bound_element == 0 && reinterpret_cast<uintptr_t>(indices) < 0x10000) {
    ++g_check.skipped_index;
    SkipNote("index offset with no element array buffer bound", reinterpret_cast<uintptr_t>(indices));
    return false;
  }
  if (count <= 0) return true;
  bool asked_highest = false, highest_known = false, asked_reads = false;
  unsigned highest = 0;
  uint32_t reads = 0;
  for (unsigned i = 0; i < 16; ++i) {
    ClientAttrib& a = g_attr[i];
    if (!a.enabled || a.buffer != 0) continue;  // a buffer is a good source: it is kept while an attribute reads it
    const uintptr_t at = reinterpret_cast<uintptr_t>(a.ptr);
    bool offset = at < 0x10000, memory = false;
    uintptr_t last = 0;
    if (!offset && check_memory) {
      if (!asked_highest) {
        asked_highest = true;
        if (indexed) {
          highest_known = HighestIndex(count, type, indices, &highest);
        } else {
          highest = static_cast<unsigned>((first > 0 ? first : 0) + count - 1);
          highest_known = true;
        }
        if (!highest_known) ++g_check.range_unknown;  // only the first vertex is tested then
      }
      const size_t elem = static_cast<size_t>(a.size) * TypeBytes(a.type);
      const size_t step = a.stride ? static_cast<size_t>(a.stride) : elem;
      last = at + step * (highest_known ? highest : 0) + elem - 1;
      memory = !MemoryReadable(at, last);
    }
    if (!offset && !memory) continue;
    if (!asked_reads) { reads = ProgramReads(); asked_reads = true; }
    if (!skip_unused && !(reads & (1u << i))) {
      static auto disable = reinterpret_cast<void (*)(GLuint)>(Real("glDisableVertexAttribArray"));
      if (disable) disable(i);
      a.enabled = false;
      g_off_for_draw |= 1u << i;
      if (++g_check.switched_off <= 3 || (g_check.switched_off & (g_check.switched_off - 1)) == 0)
        fprintf(stderr, "[gl] attribute %u (%s %p) is not read by the program: off for this draw (%ld so far)\n", i,
                offset ? "offset with no buffer" : "client memory not readable to the end", a.ptr,
                g_check.switched_off);
      continue;
    }
    RestoreOffForDraw();
    if (offset) {
      ++g_check.skipped_offset;
      SkipNote("an enabled attribute is an offset with no array buffer bound", at);
    } else {
      ++g_check.skipped_memory;
      SayMemorySkip(i, a, count, type, indices, highest, last);
    }
    return false;
  }
  return true;
}

void DrawElements(GLenum mode, GLsizei count, GLenum type, const void* indices) {
  if (!VertexStateOk(true, 0, count, type, indices)) return;
  struct OffRestore { ~OffRestore() { RestoreOffForDraw(); } } off_restore;
  // Local, 2026-11-30: the bound texture is a glGet, needed only by the diagnostics; the GL entry points are
  // looked up once; errors are checked for the first 3000 draws only (each check is two glGetError calls).
  if (GlDiagnostics()) {
    const unsigned bound = BoundTexture();
    if (TextureIsSkipped(bound)) return;
    TraceThisDraw(bound, static_cast<int>(count));
    WhoDrew(bound);
    ShowVertices(bound, count, type, indices);
  }
  NoteDraw();
  g_indices_since += count;
  static auto real = reinterpret_cast<void (*)(GLenum, GLsizei, GLenum, const void*)>(
      Real("glDrawElements"));
  static auto get_error = reinterpret_cast<GLenum (*)()>(Real("glGetError"));
  static int left = 8;
  static long checks = 3000;
  if (checks > 0) --checks;
  else left = 0;
  if (left > 0 && get_error) while (get_error()) {}
  if (!DrawStreamed(mode, count, type, indices, real))
    if (real) real(mode, count, type, indices);
  if (left <= 0) return;
  const GLenum e = get_error ? get_error() : 0;
  if (e) {
    --left;
    fprintf(stderr, "glDrawElements(mode=%#x count=%d) -> GL error %#x\n", mode,
            count, e);
  }
}

// glDrawArrays had no wrapper before 2026-12-04, so no check applied to it.
void DrawArrays(GLenum mode, GLint first, GLsizei count) {
  if (!VertexStateOk(false, first, count, 0, nullptr)) return;
  struct OffRestore { ~OffRestore() { RestoreOffForDraw(); } } off_restore;
  NoteDraw();
  static auto real = reinterpret_cast<void (*)(GLenum, GLint, GLsizei)>(Real("glDrawArrays"));
  if (real) real(mode, first, count);
}

// The same argument for textures. A GLES-only format is an enum desktop GL
// does not know, and the call that carries it leaves the texture at whatever
// it was -- which is the transparent black a fresh texture starts as, drawn
// without complaint over every frame after.
// Texture traffic counters (local, 2026-11-30), reported with ARC_MEM_STATS: the NVIDIA driver's 1 GB pool
// that grows ~100 MB/min holds RGBA4444 pixels, so either uploads outpace deletes or the same names are
// re-specified and the driver keeps the old storage.
std::atomic<long long> g_tex_gen{0}, g_tex_del{0}, g_tex_img{0}, g_tex_img_bytes{0}, g_tex_sub{0},
    g_tex_sub_bytes{0}, g_tex_img_null{0};
long long PixelBytes(GLsizei w, GLsizei h, GLenum format, GLenum type) {
  long long px = static_cast<long long>(w) * h;
  if (type == 0x8033 || type == 0x8034 || type == 0x8363) return px * 2;  // 4444, 5551, 565
  int ch = format == 0x1908 ? 4 : format == 0x1907 ? 3 : format == 0x190A ? 2 : 1;  // RGBA, RGB, LA
  return px * ch;
}

void GenTextures(GLsizei n, GLuint* ids) {
  static auto real = reinterpret_cast<void (*)(GLsizei, GLuint*)>(Real("glGenTextures"));
  if (real) real(n, ids);
  g_tex_gen.fetch_add(n, std::memory_order_relaxed);
}
void DeleteTextures(GLsizei n, const GLuint* ids) {
  static auto real = reinterpret_cast<void (*)(GLsizei, const GLuint*)>(Real("glDeleteTextures"));
  if (real) real(n, ids);
  g_tex_del.fetch_add(n, std::memory_order_relaxed);
}
// An art atlas place is 152 x 336 to 2048 x 2048 and gets a blank of that size before each picture smaller than it
// (2026-12-16: half of the 5 GB in 10 seconds of a visit to a big town). Set by the mods when a picture is ready.
thread_local int g_atlas_w = 0, g_atlas_h = 0;

void TexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format,
                   GLenum type, const void* pixels) {
  static auto real = reinterpret_cast<void (*)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum,
                                        const void*)>(Real("glTexSubImage2D"));
  if (g_atlas_w > 0) {
    const int pw = g_atlas_w, ph = g_atlas_h;
    if (w == pw && h == ph) {
      g_atlas_w = 0;  // the picture itself
    } else if (w >= pw && h >= ph && real) {
      // The blank. Only the pixels next to the picture can be sampled with it.
      constexpr int kEdge = 4;
      const int right = std::min<int>(w - pw, kEdge), below = std::min<int>(h - ph, kEdge);
      const int wide = pw + right;
      if (right > 0) real(target, level, x + pw, y, right, ph, format, type, pixels);
      if (below > 0) real(target, level, x, y + ph, wide, below, format, type, pixels);
      g_tex_sub.fetch_add((right > 0) + (below > 0), std::memory_order_relaxed);
      g_tex_sub_bytes.fetch_add(PixelBytes(right, ph, format, type) + PixelBytes(wide, below, format, type),
                                std::memory_order_relaxed);
      return;
    }
  }
  if (real) real(target, level, x, y, w, h, format, type, pixels);
  g_tex_sub.fetch_add(1, std::memory_order_relaxed);
  g_tex_sub_bytes.fetch_add(PixelBytes(w, h, format, type), std::memory_order_relaxed);
}

void TexImage2D(GLenum target, GLint level, GLint internal, GLsizei w,
                GLsizei h, GLint border, GLenum format, GLenum type,
                const void* pixels) {
  if (level == 0) NoteTexture(static_cast<int>(w), static_cast<int>(h));
  g_tex_img.fetch_add(1, std::memory_order_relaxed);
  g_tex_img_bytes.fetch_add(PixelBytes(w, h, format, type), std::memory_order_relaxed);
  if (!pixels) g_tex_img_null.fetch_add(1, std::memory_order_relaxed);
  static auto real = reinterpret_cast<void (*)(GLenum, GLint, GLint, GLsizei, GLsizei,
                                        GLint, GLenum, GLenum, const void*)>(
      Real("glTexImage2D"));
  auto get_error = reinterpret_cast<GLenum (*)()>(Real("glGetError"));
  static int left = 8;
  // Drained first, so what comes back afterwards belongs to this call and not
  // to whatever the engine did before it.
  if (left > 0 && get_error) while (get_error()) {}
  if (real)
    real(target, level, internal, w, h, border, format, type, pixels);
  if (getenv("ARC_TRACE_GL")) {
    auto get_iv = reinterpret_cast<void (*)(GLenum, GLint*)>(
        Real("glGetIntegerv"));
    GLint bound = -1;
    if (get_iv) get_iv(0x8069 /* GL_TEXTURE_BINDING_2D */, &bound);
    fprintf(stderr, "glTexImage2D tex=%d level=%d %dx%d internal=%#x type=%#x",
            bound, level, w, h, internal, type);
    // The first bytes of the image. All-zero here and the decode is the
    // problem; anything else and the sampler state is.
    if (pixels) {
      const auto* p = static_cast<const unsigned char*>(pixels);
      fprintf(stderr, " bytes");
      for (int i = 0; i < 12; ++i) fprintf(stderr, " %02x", p[i]);
    } else {
      fprintf(stderr, " empty");
    }
    fprintf(stderr, "\n");
  }
  if (left <= 0) return;
  const GLenum e = get_error ? get_error() : 0;
  if (e) {
    --left;
    fprintf(stderr,
            "glTexImage2D(%dx%d internal=%#x format=%#x type=%#x) -> GL error "
            "%#x\n", w, h, internal, format, type, e);
  }
}

// The transform every draw is placed by. A quad that is drawn with a matrix of
// zeroes, or of NaNs, produces exactly the frame a quad that is never drawn
// does -- and the matrix is the one thing here computed by lifted arithmetic
// rather than handed straight through.
// Who fills a vertex buffer.
//
// This layer's draws all start at index 0 in one of two buffers, so the
// geometry is built once and replayed every frame -- which means the draw
// call is the wrong place to look for the mistake. The moment the buffer is
// filled is the right one, and the frame ring names the guest code that did
// it. ARC_GL_BUILDER=<buffer> reports the first fill of that buffer.
void NoteBufferFill(const char* how, intptr_t size) {
  static const char* const want = getenv("ARC_GL_BUILDER");
  if (!want) return;
  auto get_int = reinterpret_cast<void (*)(GLenum, GLint*)>(
      Real("glGetIntegerv"));
  if (!get_int) return;
  GLint bound = 0;
  get_int(0x8894 /* GL_ARRAY_BUFFER_BINDING */, &bound);
  if (bound != atoi(want)) return;
  static int left = 2;
  if (left <= 0) return;
  --left;
  fprintf(stderr, "[gl] %s filled buffer %d with %lld bytes, from:\n",
          how, bound, static_cast<long long>(size));
  const size_t n = arc_frame_count();
  for (size_t i = 0; i < n && i < 28; ++i)
    fprintf(stderr, "[gl]   %#llx\n",
            static_cast<unsigned long long>(arc_frame_at(i)));
}

std::atomic<long long> g_buf_data{0}, g_buf_data_bytes{0}, g_buf_sub{0}, g_buf_sub_bytes{0}, g_buf_gen{0},
    g_buf_del{0};
void GenBuffers(GLsizei n, GLuint* ids) {
  static auto real = reinterpret_cast<void (*)(GLsizei, GLuint*)>(Real("glGenBuffers"));
  if (real) real(n, ids);
  g_buf_gen.fetch_add(n, std::memory_order_relaxed);
}
bool AttributeReads(GLuint id) {
  for (const ClientAttrib& a : g_attr)
    if (a.buffer == id) return true;
  return false;
}

void DeleteBuffers(GLsizei n, const GLuint* ids) {
  static auto real = reinterpret_cast<void (*)(GLsizei, const GLuint*)>(Real("glDeleteBuffers"));
  g_buf_del.fetch_add(n, std::memory_order_relaxed);
  // What GL does on delete, mirrored in the tracked state (local, 2026-11-30): a deleted buffer is unbound
  // from the current bindings and from every attribute that was reading from it. Such an attribute's pointer
  // is then a client pointer -- in practice a small offset like 0xc -- and drawing with it reads the first
  // page of memory inside the driver. Missing this let a Daily Challenges "Go to" crash nvoglv64.dll.
  // Since 2026-12-04 (KeepAttachedOn): a buffer an attribute still reads from is kept, as a phone driver does;
  // it is only unbound from the current bindings, and deleted once no attribute reads from it.
  std::vector<GLuint> now;
  for (GLsizei k = 0; ids && k < n; ++k) {
    const GLuint id = ids[k];
    if (!id) continue;
    g_element_data.erase(id);
    if (g_bound_array == id) g_bound_array = 0;
    if (g_bound_element == id) g_bound_element = 0;
    if (KeepAttachedOn() && AttributeReads(id)) {
      // Unbound as the game expects, but not deleted (deleting would detach it from the attributes).
      static auto bind = RealBindBuffer();
      GLint cur = 0;
      if (auto get_int = reinterpret_cast<void (*)(GLenum, GLint*)>(Real("glGetIntegerv"))) {
        get_int(0x8894 /* ARRAY_BUFFER_BINDING */, &cur);
        if (static_cast<GLuint>(cur) == id) bind(0x8892, 0);
        cur = 0;
        get_int(0x8895 /* ELEMENT_ARRAY_BUFFER_BINDING */, &cur);
        if (static_cast<GLuint>(cur) == id) bind(0x8893, 0);
      }
      g_deferred_delete.push_back(id);
      ++g_check.buffers_kept;
      static long kept = 0;
      if (++kept <= 3 || (kept & (kept - 1)) == 0)
        fprintf(stderr, "[gl] buffer %u kept after delete: an attribute still reads from it (%ld so far)\n", id,
                kept);
      continue;
    }
    now.push_back(id);
    for (ClientAttrib& a : g_attr)
      if (a.buffer == id) {
        a.buffer = 0;
        a.client = true;
        static int said = 0;
        if (said++ < 3)
          fprintf(stderr, "[gl] buffer %u deleted while attribute pointer %p still read from it (%s)\n", id,
                  a.ptr, a.enabled ? "enabled" : "disabled");
      }
  }
  if (real && !now.empty()) real(static_cast<GLsizei>(now.size()), now.data());
}

// A kept buffer is deleted once the last attribute that read from it is pointed somewhere else.
void DeleteKeptBuffers() {
  if (g_deferred_delete.empty()) return;
  static auto real = reinterpret_cast<void (*)(GLsizei, const GLuint*)>(Real("glDeleteBuffers"));
  for (size_t k = 0; k < g_deferred_delete.size();) {
    const GLuint id = g_deferred_delete[k];
    if (AttributeReads(id)) { ++k; continue; }
    if (real) real(1, &id);
    g_deferred_delete[k] = g_deferred_delete.back();
    g_deferred_delete.pop_back();
  }
}

void BufferData(GLenum target, intptr_t size, const void* data, GLenum use) {
  static auto real = reinterpret_cast<void (*)(GLenum, intptr_t, const void*,
                                        GLenum)>(Real("glBufferData"));
  if (real) real(target, size, data, use);
  g_buf_data.fetch_add(1, std::memory_order_relaxed);
  g_buf_data_bytes.fetch_add(size, std::memory_order_relaxed);
  if (target == 0x8892) NoteBufferFill("glBufferData", size);
  if (target == 0x8893) NoteElementData(0, size, data, true);
}

void BufferSubData(GLenum target, intptr_t at, intptr_t size,
                   const void* data) {
  static auto real = reinterpret_cast<void (*)(GLenum, intptr_t, intptr_t,
                                        const void*)>(Real("glBufferSubData"));
  if (real) real(target, at, size, data);
  g_buf_sub.fetch_add(1, std::memory_order_relaxed);
  g_buf_sub_bytes.fetch_add(size, std::memory_order_relaxed);
  if (target == 0x8892) NoteBufferFill("glBufferSubData", size);
  if (target == 0x8893) NoteElementData(at, size, data, false);
}

// The other half of a sprite's colour. The shader multiplies the texture by
// the vertex colour and then by this uniform, so a layer that should be a
// faint wash and a layer that should be solid differ here and nowhere else.
float g_last_uniform4[4] = {1, 1, 1, 1};

void Uniform4fv(GLint location, GLsizei count, const float* v) {
  static auto real = reinterpret_cast<void (*)(GLint, GLsizei, const float*)>(
      Real("glUniform4fv"));
  if (real) real(location, count, v);
  if (v && count >= 1) memcpy(g_last_uniform4, v, sizeof g_last_uniform4);
}

void UniformMatrix4fv(GLint location, GLsizei count, unsigned char transpose,
                      const float* v) {
  static auto real = reinterpret_cast<void (*)(GLint, GLsizei, unsigned char,
                                        const float*)>(
      Real("glUniformMatrix4fv"));
  if (real) real(location, count, transpose, v);
  // Kept so a draw can say which transform was in force when it was issued.
  // Two layers that disagree about where the world is will have set different
  // matrices, and that is visible here and nowhere else.
  if (v) memcpy(g_last_matrix, v, sizeof g_last_matrix);
  static int left = 4;
  static const bool trace_gl = getenv("ARC_TRACE_GL") != nullptr;
  if (!trace_gl || left <= 0 || !v || location < 0) return;
  --left;
  fprintf(stderr, "glUniformMatrix4fv loc=%d\n", location);
  for (int r = 0; r < 4; ++r)
    fprintf(stderr, "  % .4f % .4f % .4f % .4f\n", v[r * 4], v[r * 4 + 1],
            v[r * 4 + 2], v[r * 4 + 3]);
}

// Desktop GL keeps generic attribute 0 aliased to the fixed-function vertex
// array, and a compatibility context generates no primitives at all unless
// array 0 is enabled. GLES has no such rule, so an engine is free to start its
// attributes at 1 -- which this one does: position at 1, uvs at 2, colour at
// 3. Every draw then sets correct state, raises no error, and produces nothing.
//
// So the indices are shifted down by one on the way through, consistently for
// the binding and for the arrays. Index 0 arriving from the guest would have
// nowhere to go; it never does here, and if it ever did the shift would be the
// wrong answer rather than a silent one.
// ponytail: a shift, not a mapping table. A title that uses 0 and 1 together
// needs the table.
GLuint ShiftAttrib(GLuint index) {
  if (index) return index - 1;
  static bool said = false;
  if (!said) {
    said = true;
    fprintf(stderr, "[gl] the engine used attribute 0; not shifting it\n");
  }
  return 0;
}

void BindAttribLocation(GLuint program, GLuint index, const GLchar* name) {
  static auto real = reinterpret_cast<void (*)(GLuint, GLuint, const GLchar*)>(
      Real("glBindAttribLocation"));
  if (real) real(program, ShiftAttrib(index), name);
}

void VertexAttribPointer(GLuint index, GLint size, GLenum type,
                         unsigned char normalized, GLsizei stride,
                         const void* pointer) {
  auto real = RealAttribPointer();
  const GLuint i = ShiftAttrib(index);
  if (i < 16) {
    ClientAttrib& a = g_attr[i];
    a.client = g_bound_array == 0;
    a.buffer = g_bound_array;
    a.size = size;
    a.type = type;
    a.norm = normalized;
    a.stride = stride;
    a.ptr = pointer;
  }
  if (real)
    real(i, size, type, normalized, stride, pointer);
  DeleteKeptBuffers();
}

void EnableVertexAttribArray(GLuint index) {
  static auto real =
      reinterpret_cast<void (*)(GLuint)>(Real("glEnableVertexAttribArray"));
  const GLuint i = ShiftAttrib(index);
  if (i < 16) g_attr[i].enabled = true;
  if (real) real(i);
}

void DisableVertexAttribArray(GLuint index) {
  static auto real =
      reinterpret_cast<void (*)(GLuint)>(Real("glDisableVertexAttribArray"));
  const GLuint i = ShiftAttrib(index);
  if (i < 16) g_attr[i].enabled = false;
  if (real) real(i);
}

// A deliberate diagnostic, off unless asked for: clear to a colour nothing in
// the game would produce. A capture that comes back that colour says the
// context, the buffer and the readback are all sound and the draws are what is
// missing; a capture that comes back black says to stop looking at the draws.
void Clear(unsigned mask) {
  static int said = 0;
  if (!said) {
    said = 1;
    fprintf(stderr, "[gl] first glClear mask=%#x real=%p tint=%s\n", mask,
            Real("glClear"), getenv("ARC_GL_TINT") ? "on" : "off");
  }
  if (getenv("ARC_GL_TINT")) {
    auto cc = reinterpret_cast<void (*)(float, float, float, float)>(
        Real("glClearColor"));
    if (cc) cc(0.4f, 0.0f, 0.5f, 1.0f);
  }
  static auto real = reinterpret_cast<void (*)(unsigned)>(Real("glClear"));
  if (real) real(mask);
  // In the traced frame, every clear in order among the draws (local, 2026-12-01): a clear after the draws
  // wipes them, and the draw trace alone cannot show that.
  if (TraceFrame() && arc::ShimFrameNumber() == TraceFrame()) {
    GLint fbo = -1;
    auto get_int = reinterpret_cast<void (*)(GLenum, GLint*)>(Real("glGetIntegerv"));
    if (get_int) get_int(0x8CA6 /* GL_FRAMEBUFFER_BINDING */, &fbo);
    fprintf(stderr, "[gl] clear mask=%#x fbo %d (gl frame %d)\n", mask, fbo, g_frame + 1);
#if defined(_WIN32)
    // Who cleared: lifted functions are host functions, so the host stack is the guest call chain
    // (tools\logsum.py LOG --stacks names it).
    void* frames[48];
    const USHORT got = RtlCaptureStackBackTrace(0, 48, frames, nullptr);
    const uint64_t exe = reinterpret_cast<uint64_t>(GetModuleHandleA(nullptr));
    fprintf(stderr, "[gl] call chain of that clear:\n");
    for (USHORT i = 0; i < got; ++i) {
      const uint64_t pc = reinterpret_cast<uint64_t>(frames[i]);
      if (pc >= exe && pc < exe + 0x10000000)
        fprintf(stderr, "      host arc_boot.exe         +%#llx\n", static_cast<unsigned long long>(pc - exe));
    }
#endif
  }
  ++g_frame;
  if (PerFrameEvery() && g_frame % PerFrameEvery() == 0)
    fprintf(stderr, "[gl] frame %d: %ld draws, %lld indices in the last %d frames\n", g_frame,
            g_draws_since.exchange(0), g_indices_since.exchange(0), PerFrameEvery());
  // The function census covers one frame, so it is reported and reset here --
  // at the top of the next one. Reported for the frame named by
  // ARC_GL_TRACE_FRAME, so it lines up with that frame's draw log.
  // Reported twice: once at the start of the traced frame, which only
  // clears the tally accumulated since the program began, and again at the
  // start of the next -- and that second report is one frame's worth.
  // Whichever comes first: the frame the trace names, or the frame after the
  // census marker fired. The second is how one-time work gets its own report.
  if (arc_census_pending() ||
      (TraceFrame() &&
       (g_frame == TraceFrame() || g_frame == TraceFrame() + 1)))
    arc_census_report(getenv("ARC_FN_CENSUS_TOP")
                          ? atoi(getenv("ARC_FN_CENSUS_TOP"))
                          : 24);
  if (CensusAfter()) {
    static int frames = 0;
    static bool reported = false;
    if (++frames >= CensusAfter() && !reported) {
      reported = true;
      ReportCensus();
    }
  }
}

// Sampler state, which decides whether a complete-looking texture samples as
// itself or as black: a mipmap minification filter with no mip levels makes a
// texture incomplete, and an incomplete texture reads (0,0,0,1) everywhere.
void TexParameterf(GLenum target, GLenum pname, float value) {
  static auto real = reinterpret_cast<void (*)(GLenum, GLenum, float)>(
      Real("glTexParameterf"));
  if (real) real(target, pname, value);
  if (!getenv("ARC_TRACE_GL")) return;
  auto get_iv =
      reinterpret_cast<void (*)(GLenum, GLint*)>(Real("glGetIntegerv"));
  GLint bound = -1;
  if (get_iv) get_iv(0x8069, &bound);
  fprintf(stderr, "glTexParameterf tex=%d pname=%#x value=%#x\n", bound, pname,
          static_cast<unsigned>(value));
}

// --- the ones that take a float ------------------------------------------
//
// The dispatcher's thunk carries twelve integers and nothing in v0-v7, so a
// GL call whose argument is a float by value arrived with whatever happened to
// be in the integer slot. glTexParameterf is where that showed: every
// parameter was set to 0, which is not a valid enum, so every set was rejected
// and every texture kept the default GL_NEAREST_MIPMAP_LINEAR. With no mip
// levels that leaves the texture incomplete, and an incomplete texture samples
// as black -- a whole frame of correct draws, in black, with no GL error.
//
// These four take the context instead and read v0 onward themselves.
void CtxClearColor(Arm64Ctx* c) {
  if (GlQueueCtx(CtxClearColor, c)) return;
  static auto real = reinterpret_cast<void (*)(float, float, float, float)>(
      Real("glClearColor"));
  if (real)
    real(ARC_S_R(c, 0), ARC_S_R(c, 1), ARC_S_R(c, 2), ARC_S_R(c, 3));
}

void CtxTexParameterf(Arm64Ctx* c) {
  if (GlQueueCtx(CtxTexParameterf, c)) return;
  static auto real = reinterpret_cast<void (*)(GLenum, GLenum, float)>(
      Real("glTexParameterf"));
  if (real)
    real(static_cast<GLenum>(c->x[0]), static_cast<GLenum>(c->x[1]),
         ARC_S_R(c, 0));
}

// ---- The game's frame in a target of the port's own (2026-12-05, Nick: "parts of the graphics pipeline that would
// allow us to e.g. apply some (better) anti-aliasing") ----
//
// The game imports no framebuffer call: it draws straight to the window. With ARC_RENDER_SCALE above 1 the port
// binds a framebuffer of its own, SCALE times the window in each direction, and the game draws into that without
// knowing: the four calls of the game's that speak in pixels (glViewport, glScissor, glLineWidth, and glGetIntegerv
// for the viewport and scissor box) are multiplied or divided by the scale on the way through. Before the video,
// the F1 panel and any screenshot, the frame is copied down to the window with a linear filter (ShimGlTargetResolve;
// at scale 2 that is the average of each 2 x 2 block), and after the present the target is bound again for the next
// frame (ShimGlTargetNext). The game's own sizes, touch positions and scissor boxes stay in window pixels.
struct RenderTarget {
  GLuint fbo = 0, color = 0, depth = 0;
  int w = 0, h = 0;      // the target's size in pixels
  float scale = 1.0f;    // what the game's pixel values are multiplied by while it is bound
  bool bound = false;    // the game is drawing into it
  bool failed = false;   // it could not be made; said once, not tried again at that size
  int failed_w = 0, failed_h = 0;
};
RenderTarget g_target;
struct PixelState {
  int viewport[4] = {0, 0, 0, 0};
  int scissor[4] = {0, 0, 0, 0};
  float line = 1.0f;
  bool viewport_set = false, scissor_set = false, line_set = false;
};
PixelState g_pixels;  // what the game last asked for, in window pixels

float TargetScale() { return g_target.bound ? g_target.scale : 1.0f; }

// A box's two edges are scaled and rounded, not its origin and size, so boxes that touched still touch.
void ScaleBox(const int in[4], float s, int out[4]) {
  const int x0 = static_cast<int>(in[0] * s + (in[0] < 0 ? -0.5f : 0.5f));
  const int y0 = static_cast<int>(in[1] * s + (in[1] < 0 ? -0.5f : 0.5f));
  const int x1 = static_cast<int>((in[0] + in[2]) * s + 0.5f), y1 = static_cast<int>((in[1] + in[3]) * s + 0.5f);
  out[0] = x0, out[1] = y0, out[2] = x1 - x0, out[3] = y1 - y0;
}

void ApplyPixelState() {
  static auto viewport = reinterpret_cast<void (*)(GLint, GLint, GLsizei, GLsizei)>(Real("glViewport"));
  static auto scissor = reinterpret_cast<void (*)(GLint, GLint, GLsizei, GLsizei)>(Real("glScissor"));
  static auto line = reinterpret_cast<void (*)(float)>(Real("glLineWidth"));
  const float s = TargetScale();
  int b[4];
  if (g_pixels.viewport_set && viewport) ScaleBox(g_pixels.viewport, s, b), viewport(b[0], b[1], b[2], b[3]);
  if (g_pixels.scissor_set && scissor) ScaleBox(g_pixels.scissor, s, b), scissor(b[0], b[1], b[2], b[3]);
  if (g_pixels.line_set && line) line(g_pixels.line * s);
}

void Viewport(GLint x, GLint y, GLsizei w, GLsizei h) {
  static auto real = reinterpret_cast<void (*)(GLint, GLint, GLsizei, GLsizei)>(Real("glViewport"));
  g_pixels.viewport[0] = x, g_pixels.viewport[1] = y, g_pixels.viewport[2] = w, g_pixels.viewport[3] = h;
  g_pixels.viewport_set = true;
  int b[4];
  ScaleBox(g_pixels.viewport, TargetScale(), b);
  if (real) real(b[0], b[1], b[2], b[3]);
}

void Scissor(GLint x, GLint y, GLsizei w, GLsizei h) {
  static auto real = reinterpret_cast<void (*)(GLint, GLint, GLsizei, GLsizei)>(Real("glScissor"));
  g_pixels.scissor[0] = x, g_pixels.scissor[1] = y, g_pixels.scissor[2] = w, g_pixels.scissor[3] = h;
  g_pixels.scissor_set = true;
  int b[4];
  ScaleBox(g_pixels.scissor, TargetScale(), b);
  if (real) real(b[0], b[1], b[2], b[3]);
}

// The game is told what it asked for, not what the driver holds.
void GetIntegerv(GLenum name, GLint* out) {
  static auto real = reinterpret_cast<void (*)(GLenum, GLint*)>(Real("glGetIntegerv"));
  if (out && g_target.bound) {
    if (name == 0x0BA2 /* GL_VIEWPORT */ && g_pixels.viewport_set) {
      memcpy(out, g_pixels.viewport, sizeof g_pixels.viewport);
      return;
    }
    if (name == 0x0C10 /* GL_SCISSOR_BOX */ && g_pixels.scissor_set) {
      memcpy(out, g_pixels.scissor, sizeof g_pixels.scissor);
      return;
    }
  }
  if (real) real(name, out);
}

struct TargetGl {
  void (*GenFramebuffers)(int, GLuint*);
  void (*BindFramebuffer)(GLenum, GLuint);
  void (*FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
  void (*GenRenderbuffers)(int, GLuint*);
  void (*BindRenderbuffer)(GLenum, GLuint);
  void (*RenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
  void (*FramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
  GLenum (*CheckFramebufferStatus)(GLenum);
  void (*BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, unsigned, GLenum);
  void (*GenTextures)(int, GLuint*);
  void (*BindTexture)(GLenum, GLuint);
  void (*TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
  void (*TexParameteri)(GLenum, GLenum, GLint);
  void (*GetIntegerv)(GLenum, GLint*);
  unsigned char (*IsEnabled)(GLenum);
  void (*Enable)(GLenum);
  void (*Disable)(GLenum);
  void (*Clear)(unsigned);
  bool ok = false;
};
const TargetGl& TargetFns() {
  static TargetGl g = [] {
    TargetGl t{};
#define ARC_T(field, name) t.field = reinterpret_cast<decltype(t.field)>(Real(name))
    ARC_T(GenFramebuffers, "glGenFramebuffers");
    ARC_T(BindFramebuffer, "glBindFramebuffer");
    ARC_T(FramebufferTexture2D, "glFramebufferTexture2D");
    ARC_T(GenRenderbuffers, "glGenRenderbuffers");
    ARC_T(BindRenderbuffer, "glBindRenderbuffer");
    ARC_T(RenderbufferStorage, "glRenderbufferStorage");
    ARC_T(FramebufferRenderbuffer, "glFramebufferRenderbuffer");
    ARC_T(CheckFramebufferStatus, "glCheckFramebufferStatus");
    ARC_T(BlitFramebuffer, "glBlitFramebuffer");
    ARC_T(GenTextures, "glGenTextures");
    ARC_T(BindTexture, "glBindTexture");
    ARC_T(TexImage2D, "glTexImage2D");
    ARC_T(TexParameteri, "glTexParameteri");
    ARC_T(GetIntegerv, "glGetIntegerv");
    ARC_T(IsEnabled, "glIsEnabled");
    ARC_T(Enable, "glEnable");
    ARC_T(Disable, "glDisable");
    ARC_T(Clear, "glClear");
#undef ARC_T
    t.ok = t.GenFramebuffers && t.BindFramebuffer && t.FramebufferTexture2D && t.GenRenderbuffers &&
           t.BindRenderbuffer && t.RenderbufferStorage && t.FramebufferRenderbuffer && t.CheckFramebufferStatus &&
           t.BlitFramebuffer && t.GenTextures && t.BindTexture && t.TexImage2D && t.TexParameteri && t.GetIntegerv &&
           t.IsEnabled && t.Enable && t.Disable && t.Clear;
    return t;
  }();
  return g;
}

constexpr GLenum kFramebuffer = 0x8D40, kReadFramebuffer = 0x8CA8, kDrawFramebuffer = 0x8CA9;

// ARC_RENDER_SCALE (the F1 panel's live value first): 1 or nothing is the window itself; up to 2.
float WantedScale() {
  const char* v = LiveSetting("ARC_RENDER_SCALE");
  if (!v || !*v) return 1.0f;
  const float s = static_cast<float>(atof(v));
  if (!(s > 1.01f)) return 1.0f;
  return s > 2.0f ? 2.0f : s;
}

// The target at w x h, made or resized. False when the driver will not have it.
bool EnsureTarget(int w, int h) {
  const TargetGl& gl = TargetFns();
  if (!gl.ok) return false;
  if (g_target.fbo && g_target.w == w && g_target.h == h) return true;
  if (g_target.failed && g_target.failed_w == w && g_target.failed_h == h) return false;
  GLint max_size = 0, old_tex = 0;
  gl.GetIntegerv(0x0D33 /* GL_MAX_TEXTURE_SIZE */, &max_size);
  bool ok = w <= max_size && h <= max_size;
  if (ok) {
    gl.GetIntegerv(0x8069 /* GL_TEXTURE_BINDING_2D */, &old_tex);
    if (!g_target.fbo) {
      gl.GenFramebuffers(1, &g_target.fbo);
      gl.GenTextures(1, &g_target.color);
      gl.GenRenderbuffers(1, &g_target.depth);
    }
    gl.BindTexture(0x0DE1, g_target.color);
    gl.TexParameteri(0x0DE1, 0x2801 /* MIN_FILTER */, 0x2601 /* LINEAR */);
    gl.TexParameteri(0x0DE1, 0x2800 /* MAG_FILTER */, 0x2601);
    gl.TexParameteri(0x0DE1, 0x2802 /* WRAP_S */, 0x812F /* CLAMP_TO_EDGE */);
    gl.TexParameteri(0x0DE1, 0x2803 /* WRAP_T */, 0x812F);
    gl.TexImage2D(0x0DE1, 0, 0x8058 /* RGBA8 */, w, h, 0, 0x1908 /* RGBA */, 0x1401, nullptr);
    gl.BindTexture(0x0DE1, static_cast<GLuint>(old_tex));
    gl.BindRenderbuffer(0x8D41, g_target.depth);
    gl.RenderbufferStorage(0x8D41, 0x88F0 /* DEPTH24_STENCIL8 */, w, h);
    gl.BindRenderbuffer(0x8D41, 0);
    gl.BindFramebuffer(kFramebuffer, g_target.fbo);
    gl.FramebufferTexture2D(kFramebuffer, 0x8CE0 /* COLOR_ATTACHMENT0 */, 0x0DE1, g_target.color, 0);
    gl.FramebufferRenderbuffer(kFramebuffer, 0x821A /* DEPTH_STENCIL_ATTACHMENT */, 0x8D41, g_target.depth);
    const GLenum status = gl.CheckFramebufferStatus(kFramebuffer);
    ok = status == 0x8CD5 /* FRAMEBUFFER_COMPLETE */;
    if (ok) {
      // A new target holds nothing defined: cleared once, whatever the scissor box is.
      const bool scissor = gl.IsEnabled(0x0C11) != 0;
      if (scissor) gl.Disable(0x0C11);
      gl.Clear(0x4000 | 0x0100 | 0x0400);
      if (scissor) gl.Enable(0x0C11);
    } else {
      fprintf(stderr, "[gl] render target %dx%d is not complete (status %#x)\n", w, h, status);
    }
    gl.BindFramebuffer(kFramebuffer, 0);
  } else {
    fprintf(stderr, "[gl] render target %dx%d is larger than the driver's %d\n", w, h, max_size);
  }
  if (!ok) {
    g_target.failed = true, g_target.failed_w = w, g_target.failed_h = h;
    g_target.w = g_target.h = 0;
    return false;
  }
  g_target.w = w, g_target.h = h;
  return true;
}

void CtxLineWidth(Arm64Ctx* c) {
  if (GlQueueCtx(CtxLineWidth, c)) return;
  static auto real = reinterpret_cast<void (*)(float)>(Real("glLineWidth"));
  g_pixels.line = ARC_S_R(c, 0);
  g_pixels.line_set = true;
  if (real) real(g_pixels.line * TargetScale());
}

void CtxUniform1f(Arm64Ctx* c) {
  if (GlQueueCtx(CtxUniform1f, c)) return;
  static auto real = reinterpret_cast<void (*)(GLint, float)>(Real("glUniform1f"));
  if (real) real(static_cast<GLint>(c->x[0]), ARC_S_R(c, 0));
}

struct CtxEntry {
  const char* name;
  ArcCtxFn fn;
};
const CtxEntry kCtxTable[] = {
    {"glClearColor", CtxClearColor},
    {"glTexParameterf", CtxTexParameterf},
    {"glLineWidth", CtxLineWidth},
    {"glUniform1f", CtxUniform1f},
};

// --- one frame's graphics calls, in order (2026-12-17) -----------------------------------------------------------
//
// ARC_GL_RECORD=<frame>:<file> writes every GL call the game makes in that frame, with its arguments, the values given
// to uniforms and the index range of each draw. It answers what lies between two draws, so whether they could be one.
// Off, the game gets the functions themselves and nothing is added to a call.
using Gl12 = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                          uint64_t, uint64_t, uint64_t);
constexpr int kRecordSlots = 96;
Gl12 g_rec_real[kRecordSlots];
char g_rec_name[kRecordSlots][40];
int g_rec_used = 0;
long g_rec_frame = -1;
FILE* g_rec_out = nullptr;

bool RecordOn() {
  static const bool on = [] {
    const char* v = getenv("ARC_GL_RECORD");
    const char* colon = v ? strchr(v, ':') : nullptr;
    if (!colon) return false;
    g_rec_frame = atol(v);
    g_rec_out = fopen(colon + 1, "wb");
    return g_rec_out != nullptr;
  }();
  return on;
}

void RecordCall(int k, const uint64_t* a) {
  if (arc::ShimFrameNumber() != g_rec_frame) return;
  const char* n = g_rec_name[k];
  fprintf(g_rec_out, "%s", n);
  for (int i = 0; i < 8; ++i) fprintf(g_rec_out, " %llx", static_cast<unsigned long long>(a[i]));
  int floats = 0;
  const float* v = nullptr;
  if (strncmp(n, "glUniformMatrix4fv", 18) == 0) floats = 16, v = reinterpret_cast<const float*>(a[3]);
  else if (strcmp(n, "glUniform4fv") == 0) floats = 4, v = reinterpret_cast<const float*>(a[2]);
  else if (strcmp(n, "glUniform3fv") == 0) floats = 3, v = reinterpret_cast<const float*>(a[2]);
  else if (strcmp(n, "glUniform2fv") == 0) floats = 2, v = reinterpret_cast<const float*>(a[2]);
  if (v) {
    fprintf(g_rec_out, " |");
    for (int i = 0; i < floats; ++i) fprintf(g_rec_out, " %.5g", v[i]);
  }
  if (strcmp(n, "glDrawElements") == 0 && static_cast<uint32_t>(a[2]) == 0x1403 && a[3] > 0x10000 &&
      g_bound_element == 0) {
    const auto* ix = reinterpret_cast<const uint16_t*>(a[3]);
    unsigned lo = 65535, hi = 0;
    for (uint32_t i = 0; i < static_cast<uint32_t>(a[1]); ++i) lo = std::min<unsigned>(lo, ix[i]), hi = std::max<unsigned>(hi, ix[i]);
    fprintf(g_rec_out, " | vertices %u-%u", lo, hi);
  }
  fputc('\n', g_rec_out);
  fflush(g_rec_out);
}

template <int K>
uint64_t RecordThunk(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h,
                     uint64_t i, uint64_t j, uint64_t k, uint64_t l) {
  const uint64_t v[8] = {a, b, c, d, e, f, g, h};
  RecordCall(K, v);
  return g_rec_real[K](a, b, c, d, e, f, g, h, i, j, k, l);
}

template <int... K>
const Gl12* RecordThunks(std::integer_sequence<int, K...>) {
  static const Gl12 t[] = {RecordThunk<K>...};
  return t;
}

uint64_t Recorded(const char* name, uint64_t address) {
  if (!address || !RecordOn() || g_rec_used >= kRecordSlots) return address;
  for (const char* own : {"glGetError", "glReadPixels"})  // asked by the port itself too, and of no interest
    if (strcmp(name, own) == 0) return address;
  const int k = g_rec_used++;
  g_rec_real[k] = reinterpret_cast<Gl12>(address);
  snprintf(g_rec_name[k], sizeof g_rec_name[k], "%s", name);
  return reinterpret_cast<uint64_t>(RecordThunks(std::make_integer_sequence<int, kRecordSlots>{})[k]);
}

}  // namespace
#endif

// EGL's own loader, which the engine uses for the entry points it resolves
// lazily rather than through its import table. Leaving it unbound costs more
// than one symbol: the guest branches *through* the empty slot and stops
// there, which is what a cocos2d-x GL view does before it ever opens. Bound
// unconditionally, so the slot always holds something callable -- with no
// context it answers null, which the engine can see and act on, rather than
// jumping into nothing.
uint64_t EglGetProcAddress(const char* name) {
#if defined(ARC_HAVE_SDL2)
  if (!name || !(GlQueueOn() || SDL_GL_GetCurrentContext())) return 0;
  // The same two names are intercepted here as in the import table: an engine
  // that resolves them this way instead would otherwise reach the driver with
  // GLSL ES in hand.
  if (uint64_t a = ShimResolveGL(name)) return ShimHandOut(a, name);
  // Every name resolved this way, because the import table does not list
  // them. A float-taking entry point that arrives here reaches the driver
  // through the twelve-integer thunk, which cannot carry a float -- the same
  // fault the four above exist to avoid, on names nobody knew to look for.
  {
    static const bool trace = getenv("ARC_TRACE_GLPROC") != nullptr;
    if (trace) fprintf(stderr, "[glproc] %s\n", name);
  }
  // Announced to the dispatcher, because the guest is about to branch to it.
  // An import is announced when it binds at load time; a pointer produced this
  // late has no such moment, and without one the branch lands on host code the
  // dispatcher has never heard of and is reported as going nowhere.
  return ShimHandOut(reinterpret_cast<uint64_t>(SDL_GL_GetProcAddress(name)),
                     name);
#else
  (void)name;
  return 0;
#endif
}

// The frame the game is drawing, as the driver holds it (the town portrait's tiles, 2026-12-13): the real viewport
// and real glReadPixels, so with Smooth Edges it is the whole larger target, not the corner the game's own viewport
// numbers would name. RGBA, bottom row first, as GL returns it.
bool ShimGlReadFrame(std::vector<unsigned char>* rgba, int* w, int* h) {
#if defined(ARC_HAVE_SDL2)
  if (GlQueueOn() && !GlQueueHere()) {
    bool ok = false;
    GlRun([&] { ok = ShimGlReadFrame(rgba, w, h); });
    return ok;
  }
  static auto get = reinterpret_cast<void (*)(GLenum, GLint*)>(Real("glGetIntegerv"));
  static auto read = reinterpret_cast<void (*)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*)>(
      Real("glReadPixels"));
  if (!get || !read || !rgba || !w || !h) return false;
  GLint vp[4] = {0, 0, 0, 0};
  get(0x0BA2 /* GL_VIEWPORT */, vp);
  if (vp[2] <= 0 || vp[3] <= 0 || vp[2] > 16384 || vp[3] > 16384) return false;
  rgba->resize(static_cast<size_t>(vp[2]) * vp[3] * 4);
  read(vp[0], vp[1], vp[2], vp[3], 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */, rgba->data());
  *w = vp[2], *h = vp[3];
  return true;
#else
  (void)rgba, (void)w, (void)h;
  return false;
#endif
}

static void CtxNextAtlasPicture(Arm64Ctx* c) {
  g_atlas_w = static_cast<int>(c->x[0]);
  g_atlas_h = static_cast<int>(c->x[1]);
}
void ShimGlNextAtlasPicture(int w, int h) {
  if (GlQueueOn() && !GlQueueHere()) {  // in its place among the queued calls
    GlQueueNextPicture(w, h);
    Arm64Ctx c = {};
    c.x[0] = static_cast<uint64_t>(w), c.x[1] = static_cast<uint64_t>(h);
    if (GlQueueCtx(CtxNextAtlasPicture, &c)) return;
  }
  g_atlas_w = w;
  g_atlas_h = h;
}

static int AskVideoMemoryMb();
int ShimGlVideoMemoryMb() {
  static const int mb = [] {
    int found = 0;
    GlRun([&] { found = AskVideoMemoryMb(); });
    return found;
  }();
  return mb;
}

static int AskVideoMemoryMb() {
  {
    auto get_iv = reinterpret_cast<void (*)(GLenum, GLint*)>(Real("glGetIntegerv"));
    auto get_error = reinterpret_cast<GLenum (*)()>(Real("glGetError"));
    if (!get_iv || !get_error) return 0;
    while (get_error()) {}
    GLint kb[4] = {0, 0, 0, 0};
    get_iv(0x9047, kb);  // GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX
    if (get_error() || kb[0] <= 0) {
      kb[0] = 0;
      get_iv(0x87FC, kb);  // GL_TEXTURE_FREE_MEMORY_ATI
      if (get_error()) kb[0] = 0;
    }
    while (get_error()) {}
    return kb[0] > 0 ? kb[0] / 1024 : 0;
  }
}

// The game's frame copied down to the window, which is then what the video, the panel and a screenshot draw on and
// read. Called with the context current, after the game's frame and before those.
void ShimGlTargetResolve(int window_w, int window_h) {
#if defined(ARC_HAVE_SDL2)
  if (!g_target.bound || window_w <= 0 || window_h <= 0) return;
  const TargetGl& gl = TargetFns();
  gl.BindFramebuffer(kReadFramebuffer, g_target.fbo);
  gl.BindFramebuffer(kDrawFramebuffer, 0);
  const bool scissor = gl.IsEnabled(0x0C11) != 0;
  if (scissor) gl.Disable(0x0C11);
  gl.BlitFramebuffer(0, 0, g_target.w, g_target.h, 0, 0, window_w, window_h, 0x4000, 0x2601 /* LINEAR */);
  if (scissor) gl.Enable(0x0C11);
  gl.BindFramebuffer(kFramebuffer, 0);
#else
  (void)window_w, (void)window_h;
#endif
}

// After the present: the target bound for the game's next frame, at the scale wanted now.
void ShimGlTargetNext(int window_w, int window_h, bool hold) {
#if defined(ARC_HAVE_SDL2)
  // While a cutscene video plays the game draws straight to the window, as it did before there was a target: the
  // video covers the whole frame, and with the target bound the video showed black between its frames in Nick's
  // game (2026-12-05; not reproduced in a hidden run, cause not found).
  const float want = hold ? 1.0f : WantedScale();
  const bool was = g_target.bound;
  const float was_scale = g_target.scale;
  bool on = false;
  if (want > 1.0f && window_w > 0 && window_h > 0) {
    const int w = static_cast<int>(window_w * want + 0.5f), h = static_cast<int>(window_h * want + 0.5f);
    const bool fresh = !(g_target.fbo && g_target.w == w && g_target.h == h);
    on = EnsureTarget(w, h);
    if (on) {
      // The scale the pixel calls use is the target's real one, so a rounded size still fills exactly.
      g_target.scale = want;
      TargetFns().BindFramebuffer(kFramebuffer, g_target.fbo);
      if (fresh)
        fprintf(stderr, "[gl] the game draws into a %dx%d target (scale %.2f), copied down to the %dx%d window\n", w,
                h, want, window_w, window_h);
    }
  }
  if (!on && was) {
    TargetFns().BindFramebuffer(kFramebuffer, 0);
    fprintf(stderr, "[gl] the game draws straight to the window again\n");
  }
  g_target.bound = on;
  if (on != was || (on && was_scale != g_target.scale)) ApplyPixelState();
#else
  (void)window_w, (void)window_h, (void)hold;
#endif
}

void ShimRegisterGL() {
#if defined(ARC_HAVE_SDL2)
  for (const CtxEntry& e : kCtxTable)
    arc_register_ctx_native(reinterpret_cast<uint64_t>(e.fn), e.name, e.fn);
#endif
}

void ShimGLReport(FILE* out) {
  fprintf(out,
          "[memstats] gl textures: gen %lld, delete %lld, glTexImage2D %lld (%lld MB, %lld with no pixels), "
          "glTexSubImage2D %lld (%lld MB)\n",
          g_tex_gen.load(), g_tex_del.load(), g_tex_img.load(), g_tex_img_bytes.load() >> 20,
          g_tex_img_null.load(), g_tex_sub.load(), g_tex_sub_bytes.load() >> 20);
  fprintf(out,
          "[memstats] gl buffers: gen %lld, delete %lld, glBufferData %lld (%lld MB), glBufferSubData %lld (%lld MB)\n",
          g_buf_gen.load(), g_buf_del.load(), g_buf_data.load(), g_buf_data_bytes.load() >> 20, g_buf_sub.load(),
          g_buf_sub_bytes.load() >> 20);
  fprintf(out, "[memstats] gl streamed draws %lld (%lld MB)\n", g_streamed.load(), g_streamed_bytes.load() >> 20);
}

static uint64_t ResolveGlPlain(const char* name) {
  if (strcmp(name, "eglGetProcAddress") == 0)
    return reinterpret_cast<uint64_t>(&EglGetProcAddress);
#if defined(ARC_HAVE_SDL2)
  if (strncmp(name, "gl", 2) != 0) return 0;
  // Before the context check: these are ours, not the driver's.
  for (const CtxEntry& e : kCtxTable)
    if (strcmp(e.name, name) == 0) return reinterpret_cast<uint64_t>(e.fn);
  // No context, no GL driver to ask. The window is opened before the engine is
  // loaded precisely so this can answer.
  if (!SDL_GL_GetCurrentContext()) return 0;
  if (strcmp(name, "glViewport") == 0) return reinterpret_cast<uint64_t>(&Viewport);
  if (strcmp(name, "glScissor") == 0) return reinterpret_cast<uint64_t>(&Scissor);
  if (strcmp(name, "glGetIntegerv") == 0) return reinterpret_cast<uint64_t>(&GetIntegerv);
  if (strcmp(name, "glShaderSource") == 0)
    return reinterpret_cast<uint64_t>(&ShaderSource);
  if (strcmp(name, "glCompileShader") == 0)
    return reinterpret_cast<uint64_t>(&CompileShader);
  if (strcmp(name, "glLinkProgram") == 0)
    return reinterpret_cast<uint64_t>(&LinkProgram);
  if (strcmp(name, "glDrawElements") == 0)
    return reinterpret_cast<uint64_t>(&DrawElements);
  if (strcmp(name, "glDrawArrays") == 0)
    return reinterpret_cast<uint64_t>(&DrawArrays);
  if (strcmp(name, "glTexImage2D") == 0)
    return reinterpret_cast<uint64_t>(&TexImage2D);
  if (strcmp(name, "glTexSubImage2D") == 0)
    return reinterpret_cast<uint64_t>(&TexSubImage2D);
  if (strcmp(name, "glBindBuffer") == 0)
    return reinterpret_cast<uint64_t>(&BindBuffer);
  if (strcmp(name, "glGenBuffers") == 0)
    return reinterpret_cast<uint64_t>(&GenBuffers);
  if (strcmp(name, "glDeleteBuffers") == 0)
    return reinterpret_cast<uint64_t>(&DeleteBuffers);
  if (strcmp(name, "glGenTextures") == 0)
    return reinterpret_cast<uint64_t>(&GenTextures);
  if (strcmp(name, "glDeleteTextures") == 0)
    return reinterpret_cast<uint64_t>(&DeleteTextures);
  if (strcmp(name, "glTexParameterf") == 0)
    return reinterpret_cast<uint64_t>(&TexParameterf);
  if (strcmp(name, "glUniformMatrix4fv") == 0)
    return reinterpret_cast<uint64_t>(&UniformMatrix4fv);
  if (strcmp(name, "glUniform4fv") == 0)
    return reinterpret_cast<uint64_t>(&Uniform4fv);
  if (strcmp(name, "glBufferData") == 0)
    return reinterpret_cast<uint64_t>(&BufferData);
  if (strcmp(name, "glBufferSubData") == 0)
    return reinterpret_cast<uint64_t>(&BufferSubData);
  if (strcmp(name, "glClear") == 0)
    return reinterpret_cast<uint64_t>(&Clear);
  if (strcmp(name, "glBindAttribLocation") == 0)
    return reinterpret_cast<uint64_t>(&BindAttribLocation);
  if (strcmp(name, "glVertexAttribPointer") == 0)
    return reinterpret_cast<uint64_t>(&VertexAttribPointer);
  if (strcmp(name, "glEnableVertexAttribArray") == 0)
    return reinterpret_cast<uint64_t>(&EnableVertexAttribArray);
  if (strcmp(name, "glDisableVertexAttribArray") == 0)
    return reinterpret_cast<uint64_t>(&DisableVertexAttribArray);
  return reinterpret_cast<uint64_t>(SDL_GL_GetProcAddress(name));
#else
  (void)name;
  return 0;
#endif
}

uint64_t ShimResolveGL(const char* name) {
#if defined(ARC_HAVE_SDL2)
  uint64_t a = 0;
  if (strncmp(name, "gl", 2) == 0) GlRun([&] { a = ResolveGlPlain(name); });  // asks the driver, so on its thread
  else a = ResolveGlPlain(name);
  if (strncmp(name, "gl", 2) == 0) {
    for (const CtxEntry& e : kCtxTable)
      if (strcmp(e.name, name) == 0) return a;  // takes the game's registers, not arguments
    return Recorded(name, GlQueueWrap(name, a));
  }
  return a;
#else
  return ResolveGlPlain(name);
#endif
}

void ShimGlDrawCheckReport() {
  fprintf(stderr,
          "[gl] draw check: %ld draws (%ld through glDrawArrays), skipped %ld (index %ld, offset %ld, memory %ld), "
          "attributes switched off %ld, range unknown %ld, buffers kept %ld\n",
          g_check.draws, g_check.arrays, g_check.skipped_index + g_check.skipped_offset + g_check.skipped_memory,
          g_check.skipped_index, g_check.skipped_offset, g_check.skipped_memory, g_check.switched_off,
          g_check.range_unknown, g_check.buffers_kept);
}

}  // namespace arc
