// File I/O, directories and memory mapping.
//
// This is the layer where an Android ABI actually has to be reproduced rather
// than forwarded. The host has `open`, `stat` and `readdir` too, but they are
// not the same functions: Bionic's `O_CREAT` is 0100 and the Microsoft CRT's is
// 0x100, and Bionic's `struct stat` and `struct dirent` have layouts of their
// own. The engine allocated those structs and reads the fields back at fixed
// offsets, so we fill them field by field at Bionic's offsets instead of
// letting the host write its own shape into them.
//
// The struct layouts below are the Linux arm64 kernel ABI, which Bionic uses
// unchanged. They are stable and public, but they are also the highest-risk
// thing in this file: if file operations misbehave in a way that looks like
// garbage sizes or modes, `GuestStat` is the first place to look.
//
// Descriptors are the host's own, because every call that consumes one routes
// through this file.

#include <cctype>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <random>
#include <set>
#include <string>

#include <map>
#include "shim.h"

#if defined(_WIN32)
#include <winsock2.h>
#include <windows.h>
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace arc {
namespace {

// --- Bionic / Linux arm64 ABI ----------------------------------------------

struct GuestTimespec {
  int64_t tv_sec;
  int64_t tv_nsec;
};

struct GuestStat {
  uint64_t st_dev;
  uint64_t st_ino;
  uint32_t st_mode;
  uint32_t st_nlink;
  uint32_t st_uid;
  uint32_t st_gid;
  uint64_t st_rdev;
  uint64_t __pad1;
  int64_t st_size;
  int32_t st_blksize;
  int32_t __pad2;
  int64_t st_blocks;
  GuestTimespec st_atim;
  GuestTimespec st_mtim;
  GuestTimespec st_ctim;
  uint32_t __unused4;
  uint32_t __unused5;
};
static_assert(sizeof(GuestStat) == 128, "Linux arm64 struct stat is 128 bytes");

struct GuestDirent {
  uint64_t d_ino;
  int64_t d_off;
  uint16_t d_reclen;
  uint8_t d_type;
  char d_name[256];
};

constexpr uint32_t kGuestIfmt = 0170000;
constexpr uint32_t kGuestIfreg = 0100000;
constexpr uint32_t kGuestIfdir = 0040000;
constexpr uint8_t kGuestDtDir = 4;
constexpr uint8_t kGuestDtReg = 8;

// Bionic's open flags are octal Linux values and share only the low two bits
// with the Microsoft CRT's. Translating them is not optional: passing Bionic's
// O_CREAT (64) straight to _open sets _O_APPEND|... and silently does the wrong
// thing rather than failing.
constexpr int kGuestOCreat = 0100;
constexpr int kGuestOExcl = 0200;
constexpr int kGuestOTrunc = 01000;
constexpr int kGuestOAppend = 02000;

int TranslateOpenFlags(int guest_flags) {
#if defined(_WIN32)
  int host = guest_flags & 3;  // RDONLY/WRONLY/RDWR agree
  if (guest_flags & kGuestOCreat) host |= _O_CREAT;
  if (guest_flags & kGuestOExcl) host |= _O_EXCL;
  if (guest_flags & kGuestOTrunc) host |= _O_TRUNC;
  if (guest_flags & kGuestOAppend) host |= _O_APPEND;
  // Android has no text mode; a translated newline would corrupt assets.
  return host | _O_BINARY;
#else
  return guest_flags;
#endif
}

#if defined(_WIN32)
void FillStat(const struct __stat64& in, GuestStat* out) {
  memset(out, 0, sizeof(*out));
  out->st_dev = in.st_dev;
  out->st_ino = in.st_ino;
  out->st_nlink = in.st_nlink;
  out->st_uid = in.st_uid;
  out->st_gid = in.st_gid;
  out->st_rdev = in.st_rdev;
  out->st_size = in.st_size;
  out->st_blksize = 4096;
  out->st_blocks = (in.st_size + 511) / 512;
  out->st_atim.tv_sec = in.st_atime;
  out->st_mtim.tv_sec = in.st_mtime;
  out->st_ctim.tv_sec = in.st_ctime;
  // The CRT reports _S_IFDIR/_S_IFREG, which happen to match Linux's values,
  // but the permission bits do not survive: synthesise something sane.
  out->st_mode = (in.st_mode & _S_IFDIR) ? (kGuestIfdir | 0755)
                                         : (kGuestIfreg | 0644);
}
#endif

// Which paths the engine actually asks for, and whether they were there. A
// title that cannot find its own files says so in its own words much later, if
// at all -- and by then the name it looked for is the one thing missing from
// the account.
bool TracingFiles() {
  static const bool on = getenv("ARC_TRACE_FILES") != nullptr;
  return on;
}

void TraceFile(const char* what, const char* path, bool found) {
  if (TracingFiles())
    fprintf(stderr, "[file] %-8s %-5s %s\n", what, found ? "ok" : "MISS",
            path ? path : "(null)");
}

// Slow opens (local, 2026-12-06). Some starts spend 6 to 8 s in the frame that opens the index file of every
// package, and others none; a timing outside the game put the cost in opening a file, not in reading it (CODE-MAP
// section 1, A slow first start). This times every open the game makes (path mapping, the overlay lookup and the
// open itself) and logs the ones over ARC_SLOW_OPEN_MS (default 5; 0 switches the lines off), at most 40 lines a
// session, and a running total every 250 opens, so a slow start names its files and a fast one shows the baseline:
//   [file] slow open: 8.1 ms  fopen  D:\...\0
//   [file] opens so far: 500, 1612 ms in all; 203 over 5 ms (1570 ms); slowest 9.3 ms
struct OpenTimer {
  using Clock = std::chrono::steady_clock;
  const char* what;
  Clock::time_point start = Clock::now();
  explicit OpenTimer(const char* w) : what(w) {}
  void Done(const char* path) {
    static std::mutex mu;
    static long count = 0, slow = 0, lines = 0;
    static double total = 0, slow_total = 0, slowest = 0;
    static const double limit = [] {
      const char* v = getenv("ARC_SLOW_OPEN_MS");
      return v ? atof(v) : 5.0;
    }();
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    std::lock_guard<std::mutex> lock(mu);
    ++count;
    total += ms;
    if (ms > slowest) slowest = ms;
    if (limit > 0 && ms >= limit) {
      ++slow;
      slow_total += ms;
      if (++lines <= 40) fprintf(stderr, "[file] slow open: %.1f ms  %s  %s\n", ms, what, path ? path : "(null)");
    }
    if (count % 250 == 0)
      fprintf(stderr, "[file] opens so far: %ld, %.0f ms in all; %ld over %.0f ms (%.0f ms); slowest %.1f ms\n",
              count, total, slow, limit, slow_total, slowest);
  }
};

// ARC_PATH_MAP="GUESTPREFIX=HOSTDIR[;GUESTPREFIX=HOSTDIR...]" (local, 2026-11-30). An absolute Android path
// otherwise reaches the Windows CRT unchanged and names nothing. Added for the game's own curl/OpenSSL, whose
// trust store is Android's /system/etc/security/cacerts (hashed PEM files); without it every https peer fails
// verification. Returns the path to use: the mapped one in a thread-local buffer, or the original.
// New game scripts in the session that downloads them (local, 2026-12-05). The server sometimes sends a new scripts
// package, dlc\Main\gamescripts-rNNN (file 0 its index, file 1 the archive), and the game reads it in the same
// session. The overlay only has the revisions there were when the launcher last ran, so the game ran on the plain
// scripts until a restart: winter back, no script mods (Nick, 2026-12-05, "it reverted to winter again").
// ARC_OVERLAY_REFRESH_CMD is the launcher's own command that adds a modded copy of every revision the overlay lacks
// (tools\mod_scripts.py --new-scripts-only: it only adds a folder, built aside and moved in whole). When the game
// opens file 0 or 1 of such a revision for reading, and both files are there, the command is run first and the
// game waits for it; the open then goes to the modded copy. A package still being downloaded makes the command fail
// (it checks the index and the archive); it is tried again at a later read, three times at most.
// What the game does with a package it downloads (test run refresh-a, file trace): the zip goes to DOWNLOADCACHE,
// files 0 and 1 are written from it, then file 0 is read once and compared with the server's index, then the
// archive (file 1) is opened and file 0 read again. A modded file 0 at that first read fails the comparison and
// the game downloads the package again (the first version of this did that, and the second unzip was written
// into the overlay over the modded copy). So: a write is never redirected to the overlay; after a write to a
// package, everything up to and including the next read of its file 0 gets the game's own files; the command
// runs at the read after that.
// rel is the path below the asset root. True, with the revision's folder in *folder, for file 0 or 1 of a scripts
// package.
bool ScriptsPackageFile(const char* rel, std::string* folder) {
  static const char kPrefix[] = "/dlc/main/gamescripts-r";
  size_t i = 0;
  for (; kPrefix[i]; ++i) {
    char c = rel[i];
    if (c == '\\') c = '/';
    if (tolower(static_cast<unsigned char>(c)) != kPrefix[i]) return false;
  }
  size_t j = i;
  while (isdigit(static_cast<unsigned char>(rel[j]))) ++j;
  if (j == i || (rel[j] != '/' && rel[j] != '\\')) return false;
  const char* file = rel + j + 1;
  if ((file[0] != '0' && file[0] != '1') || file[1] != 0) return false;
  folder->assign(rel, j);
  return true;
}

// Packages the game has written in this session and not yet verified (see above), by folder below the asset root.
std::mutex g_written_mu;
std::set<std::string> g_written;

void NotePackageWritten(const std::string& folder) {
  std::lock_guard<std::mutex> held(g_written_mu);
  g_written.insert(folder);
}

// True while the package is between its download and the end of the game's check of it: the caller then uses the
// game's own file. The read of file 0 that is the check ends that state.
bool PackageBeingVerified(const std::string& folder, bool read_of_index) {
  std::lock_guard<std::mutex> held(g_written_mu);
  auto it = g_written.find(folder);
  if (it == g_written.end()) return false;
  if (read_of_index) {
    g_written.erase(it);
    fprintf(stderr, "[file] overlay: %s was downloaded in this session; its check reads the game's own file\n",
            folder.c_str() + 1);
  }
  return true;
}

bool FileWithBytes(const std::string& path) {
  struct stat st{};
  return ::stat(path.c_str(), &st) == 0 && (st.st_mode & S_IFMT) == S_IFREG && st.st_size > 0;
}

bool PackageIn(const std::string& dir) { return FileWithBytes(dir + "/0") && FileWithBytes(dir + "/1"); }

// Runs the launcher's command with no window and waits for it. Its output goes to ARC_OVERLAY_REFRESH_LOG.
// Returns the exit code, or -1 when it could not be started or did not finish in three minutes.
int RunRefreshCommand(const char* command) {
#if defined(_WIN32)
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  const char* log = getenv("ARC_OVERLAY_REFRESH_LOG");
  HANDLE out = CreateFileA(log && *log ? log : "NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  HANDLE in = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
  STARTUPINFOA si{};
  si.cb = sizeof si;
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = in;
  si.hStdOutput = out;
  si.hStdError = out;
  PROCESS_INFORMATION pi{};
  std::string line(command);
  int code = -1;
  if (CreateProcessA(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
    if (WaitForSingleObject(pi.hProcess, 180000) == WAIT_OBJECT_0) {
      DWORD exit_code = 0;
      if (GetExitCodeProcess(pi.hProcess, &exit_code)) code = static_cast<int>(exit_code);
    } else {
      TerminateProcess(pi.hProcess, 1);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  }
  if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
  if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
  return code;
#else
  return system(command);
#endif
}

// True when this call added the revision's modded copy to the overlay.
bool AddScriptsToOverlay(const char* overlay, const char* root, const std::string& folder) {
  static const char* const command = getenv("ARC_OVERLAY_REFRESH_CMD");
  if (!command || !*command) return false;
  static std::mutex mu;
  static std::map<std::string, int> tries;
  std::lock_guard<std::mutex> held(mu);
  const std::string in_overlay = std::string(overlay) + folder;
  if (PackageIn(in_overlay)) return false;                   // the usual case: one stat and out
  if (!PackageIn(std::string(root) + folder)) return false;  // not downloaded yet
  int& n = tries[folder];
  if (n >= 3) return false;
  ++n;
  fprintf(stderr, "[file] overlay: new game scripts %s are not in the overlay; adding the mods to them, the game "
                  "waits (try %d)\n", folder.c_str() + 1, n);
  const auto t0 = std::chrono::steady_clock::now();
  const int code = RunRefreshCommand(command);
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  const bool added = PackageIn(in_overlay);
  fprintf(stderr, "[file] overlay: %s after %.1f s (exit code %d)%s\n",
          added ? "mods added to the new game scripts" : "the mods were NOT added to the new game scripts", seconds,
          code, added ? "" : "; this session reads the plain scripts unless a later try works");
  return added;
}

// Asset overlay (local, 2026-11-30, for mods): ARC_ASSET_OVERLAY=DIR. A file the game opens under the asset root
// (ShimAssetRoot, work\assets) that also exists at the same relative path under DIR is opened from DIR instead --
// e.g. a modded copy of the scripts package (tools\mod_scripts.py) without touching the game's own files, so the
// stable build, which shares work\assets, only sees it when its launch sets the variable. Existence is cached.
// use: kOpenRead / kOpenWrite for an open, kOther for stat, access and directory listing. A file opened for
// writing is never redirected (2026-12-05): the overlay holds the mods' copies, and the game writing a package
// it downloads again would replace one with the plain file.
enum PathUse { kOther = 0, kOpenRead = 1, kOpenWrite = 2 };
const char* OverlayPath(const char* path, int use) {
  static const char* const overlay = getenv("ARC_ASSET_OVERLAY");
  if (!overlay || !*overlay || !path) return path;
  const char* root = ShimAssetRoot();
  if (!root || !*root) return path;
  auto same = [](char a, char b) {
    if (a == '\\') a = '/';
    if (b == '\\') b = '/';
    return tolower(static_cast<unsigned char>(a)) == tolower(static_cast<unsigned char>(b));
  };
  size_t n = 0;
  while (root[n] && path[n] && same(root[n], path[n])) ++n;
  if (root[n] != 0 || (path[n] != '/' && path[n] != '\\')) return path;
  static std::mutex mu;
  static std::map<std::string, std::string> cache;  // asset path -> overlay path, or "" for none
  std::string scripts;
  const bool package = ScriptsPackageFile(path + n, &scripts);
  if (use == kOpenWrite) {
    if (package) NotePackageWritten(scripts);
    return path;
  }
  if (package && PackageBeingVerified(scripts, use == kOpenRead && path[strlen(path) - 1] == '0')) return path;
  const bool added = package && use == kOpenRead && AddScriptsToOverlay(overlay, root, scripts);
  std::lock_guard<std::mutex> held(mu);
  if (added) {
    // Answers of "not in the overlay" are out of date for the new package. Only those are dropped: a caller
    // on another thread may still hold the text of an entry that names an overlay file.
    for (auto e = cache.begin(); e != cache.end();) e = e->second.empty() ? cache.erase(e) : std::next(e);
  }
  auto it = cache.find(path);
  if (it == cache.end()) {
    std::string candidate = std::string(overlay) + (path + n);
    struct stat st{};
    // Regular files only: a folder that also exists in the overlay must not be redirected, or a listing of it
    // would show only the overlay's files (run zb1 redirected dlc and dlc\Main).
    const bool exists = ::stat(candidate.c_str(), &st) == 0 && (st.st_mode & S_IFMT) == S_IFREG;
    it = cache.emplace(path, exists ? candidate : std::string()).first;
    if (exists) fprintf(stderr, "[file] overlay: %s\n", candidate.c_str());
    // The scripts package the game reads is written down in the overlay (scripts_used.txt, its folder's name): the
    // launcher keeps that one modded besides the one downloaded last, which is not the same one when the server
    // lists an older package (the local server does; tools\mod_scripts.py --current-only, 2026-12-21).
    if (exists && package) {
      const std::string note = std::string(overlay) + "/scripts_used.txt";
      const size_t slash = scripts.find_last_of("/\\");
      const std::string name = scripts.substr(slash == std::string::npos ? 0 : slash + 1);
      bool noted = false;  // one line a package, each once
      if (FILE* f = fopen(note.c_str(), "rb")) {
        char line[128];
        while (!noted && fgets(line, sizeof line, f)) noted = strncmp(line, name.c_str(), name.size()) == 0 && line[name.size()] <= ' ';
        fclose(f);
      }
      if (!noted)
        if (FILE* f = fopen(note.c_str(), "ab")) {
          fprintf(f, "%s\n", name.c_str());
          fclose(f);
        }
    }
  }
  return it->second.empty() ? path : it->second.c_str();
}

const char* MapGuestPath(const char* path, int use = kOther) {
  static const char* const spec = getenv("ARC_PATH_MAP");
  if (!spec || !path || path[0] != '/') return OverlayPath(path, use);
  thread_local std::string mapped;
  for (const char* p = spec; *p;) {
    const char* end = strchr(p, ';');
    const std::string item(p, end ? static_cast<size_t>(end - p) : strlen(p));
    const size_t eq = item.find('=');
    if (eq != std::string::npos) {
      const std::string from = item.substr(0, eq);
      if (!from.empty() && strncmp(path, from.c_str(), from.size()) == 0 &&
          (path[from.size()] == 0 || path[from.size()] == '/')) {
        mapped = item.substr(eq + 1) + (path + from.size());
        return OverlayPath(mapped.c_str(), use);
      }
    }
    if (!end) break;
    p = end + 1;
  }
  return OverlayPath(path, use);
}

// Which file a stream is, so that closing it can be traced by name.
//
// A trace of opens with no closes answers "did it find the file" and nothing
// about lifetime, which is the question when a fault looks like something
// reading through a handle another part of the engine has already let go.
// Only kept while tracing: otherwise it is a map insertion per fopen for
// nobody's benefit.
std::mutex g_open_lock;
std::map<FILE*, std::string> g_open_paths;

void RememberOpen(FILE* f, const char* path) {
  if (!TracingFiles() || !f) return;
  std::lock_guard<std::mutex> held(g_open_lock);
  g_open_paths[f] = path ? path : "(null)";
}

void TraceCloseImpl(FILE* f) {
  if (!TracingFiles()) return;
  std::string path = "(never opened here)";
  {
    std::lock_guard<std::mutex> held(g_open_lock);
    auto it = g_open_paths.find(f);
    if (it != g_open_paths.end()) {
      path = it->second;
      g_open_paths.erase(it);
    }
  }
  fprintf(stderr, "[file] %-8s %-5s %s\n", "fclose", "ok", path.c_str());
}

}  // namespace

// fclose lives in the posix half of the shim; the map of open paths lives
// here, next to fopen that fills it.
void ShimTraceClose(void* stream) {
  TraceCloseImpl(static_cast<FILE*>(stream));
}

namespace {

int StatPath(const char* path, GuestStat* out) {
#if defined(_WIN32)
  struct __stat64 st;
  if (_stat64(path, &st) != 0) return -1;
  FillStat(st, out);
  return 0;
#else
  struct stat st;
  if (::stat(path, &st) != 0) return -1;
  memset(out, 0, sizeof(*out));
  out->st_mode = st.st_mode;
  out->st_size = st.st_size;
  out->st_ino = st.st_ino;
  out->st_nlink = st.st_nlink;
  out->st_blksize = st.st_blksize;
  out->st_blocks = st.st_blocks;
  out->st_mtim.tv_sec = st.st_mtime;
  return 0;
#endif
}

int Stat(const char* path, GuestStat* out) {
  path = MapGuestPath(path);
  const int rc = StatPath(path, out);
  TraceFile("stat", path, rc == 0);
  return rc;
}
int Lstat(const char* path, GuestStat* out) { return Stat(path, out); }

int Fstat(int fd, GuestStat* out) {
#if defined(_WIN32)
  struct __stat64 st;
  if (_fstat64(fd, &st) != 0) return -1;
  FillStat(st, out);
  return 0;
#else
  struct stat st;
  if (::fstat(fd, &st) != 0) return -1;
  memset(out, 0, sizeof(*out));
  out->st_mode = st.st_mode;
  out->st_size = st.st_size;
  out->st_blksize = st.st_blksize;
  return 0;
#endif
}

// `/dev/urandom` is not a file to be translated; it is the interface to the
// system's entropy, and the host has its own. Without it the C++ runtime's
// std::random_device throws out of a *static initialiser* -- so the engine
// terminates before anything runs, and the only clue is an abort message
// several frames into the terminate handler. Worth an explicit answer.
constexpr int kRandomFd = 0x7000000;

bool IsRandomDevice(const char* path) {
  return path && (strcmp(path, "/dev/urandom") == 0 ||
                  strcmp(path, "/dev/random") == 0);
}

void FillRandom(void* buf, size_t n) {
  static std::mutex lock;
  static std::random_device source;
  std::lock_guard<std::mutex> held(lock);
  auto* out = static_cast<unsigned char*>(buf);
  size_t i = 0;
  while (i < n) {
    const unsigned int bits = source();
    for (size_t b = 0; b < sizeof(bits) && i < n; ++b, ++i)
      out[i] = static_cast<unsigned char>(bits >> (b * 8));
  }
}

// fopen is the other door onto the same problem the flags above solve, and it
// was left standing open. Bionic has no text mode, so a title writes "r" and
// means "rb"; the UCRT takes "r" literally, drops every 0x0D that precedes a
// 0x0A and stops at the first 0x1A. A pack file read that way comes back
// shorter than it is with holes in the middle -- which does not fail, it
// decodes to an image 0 pixels wide, uploads cleanly, and draws nothing.
FILE* Fopen(const char* path, const char* mode) {
  char binary[8] = {0};
  size_t n = 0;
  bool has_b = false;
  for (const char* m = mode ? mode : "r"; *m && n < sizeof binary - 2; ++m) {
    if (*m == 'b') has_b = true;
    binary[n++] = *m;
  }
  if (!has_b) binary[n++] = 'b';
  OpenTimer timer("fopen");
  path = MapGuestPath(path, binary[0] == 'r' && !strchr(binary, '+') ? kOpenRead : kOpenWrite);
  FILE* f = fopen(path, binary);
  timer.Done(path);
  TraceFile("fopen", path, f != nullptr);
  RememberOpen(f, path);
  return f;
}

FILE* Freopen(const char* path, const char* mode, FILE* stream) {
  char binary[8] = {0};
  size_t n = 0;
  bool has_b = false;
  for (const char* m = mode ? mode : "r"; *m && n < sizeof binary - 2; ++m) {
    if (*m == 'b') has_b = true;
    binary[n++] = *m;
  }
  if (!has_b) binary[n++] = 'b';
  FILE* f = freopen(path, binary, stream);
  TraceFile("freopen", path, f != nullptr);
  return f;
}

int Open(const char* path, int flags, ...) {
  if (IsRandomDevice(path)) return kRandomFd;
  OpenTimer timer("open");
  path = MapGuestPath(path, (flags & 3) == 0 ? kOpenRead : kOpenWrite);  // O_RDONLY or not
#if defined(_WIN32)
  const int fd = _open(path, TranslateOpenFlags(flags), _S_IREAD | _S_IWRITE);
#else
  const int fd = ::open(path, flags, 0644);
#endif
  timer.Done(path);
  TraceFile("open", path, fd >= 0);
  return fd;
}
int Open2(const char* path, int flags) { return Open(path, flags); }

#if defined(_WIN32)
// On Linux a socket is a file descriptor and read()/write()/close() work on it.
// On Windows a SOCKET is a different namespace entirely, and the CRT's _read
// on one fails with EBADF -- so an HTTP client that opens a connection, sends
// its request and reads the reply gets a connection it can never read from.
// Nothing reports that as a network error; the caller just times out.
//
// Asking Winsock for the socket type is the cheap way to tell the two apart:
// it answers for a socket and fails for anything else.
//
// ponytail: this assumes a CRT descriptor is never also a valid SOCKET value.
// They are separate namespaces and small descriptors are not socket handles in
// practice, but the two could collide. Keep a set of the descriptors the socket
// shim handed out if that ever bites.
// Sockets the guest has asked to be non-blocking; see Fcntl below.
std::mutex g_nonblock_lock;
std::set<int> g_nonblock;

bool IsSocket(int fd) {
  int type = 0;
  int len = sizeof type;
  return ::getsockopt(static_cast<SOCKET>(fd), SOL_SOCKET, SO_TYPE,
                      reinterpret_cast<char*>(&type), &len) == 0;
}
#endif

int Close(int fd) {
  if (fd == kRandomFd) return 0;
#if defined(_WIN32)
  if (IsSocket(fd)) {
    {
      std::lock_guard<std::mutex> g(g_nonblock_lock);
      g_nonblock.erase(fd);
    }
    return ::closesocket(static_cast<SOCKET>(fd));
  }
  return _close(fd);
#else
  return ::close(fd);
#endif
}
int64_t Read(int fd, void* buf, uint64_t n) {
  if (fd == kRandomFd) {
    FillRandom(buf, static_cast<size_t>(n));
    return static_cast<int64_t>(n);
  }
#if defined(_WIN32)
  if (IsSocket(fd)) {
    const int rc = ::recv(static_cast<SOCKET>(fd), static_cast<char*>(buf),
                          static_cast<int>(n), 0);
    if (rc < 0) ShimNetErrno();
    ShimNoteNetIo(false, rc);
    return rc;
  }
  return _read(fd, buf, static_cast<unsigned>(n));
#else
  return ::read(fd, buf, n);
#endif
}
int64_t ReadChk(int fd, void* buf, uint64_t n, uint64_t) {
  return Read(fd, buf, n);
}
int64_t Write(int fd, const void* buf, uint64_t n) {
#if defined(_WIN32)
  if (IsSocket(fd)) {
    const int rc = ::send(static_cast<SOCKET>(fd), static_cast<const char*>(buf),
                          static_cast<int>(n), 0);
    if (rc < 0) ShimNetErrno();
    ShimNoteNetIo(true, rc);
    return rc;
  }
  return _write(fd, buf, static_cast<unsigned>(n));
#else
  return ::write(fd, buf, n);
#endif
}
int64_t Lseek(int fd, int64_t off, int whence) {
#if defined(_WIN32)
  return _lseeki64(fd, off, whence);
#else
  return ::lseek(fd, off, whence);
#endif
}

int Access(const char* path, int mode) {
  path = MapGuestPath(path);
#if defined(_WIN32)
  // Bionic's X_OK (1) has no Windows meaning and _access rejects it.
  return _access(path, mode == 1 ? 0 : mode);
#else
  return ::access(path, mode);
#endif
}

// Every component, not just the last one. Both the CRT's _mkdir and POSIX's
// mkdir fail when a parent is missing, and a title asks for the whole path at
// once -- on Android its data directory is built by the framework before any
// native code runs, so the engine has never had to make the parents itself.
// Here nothing built them, so the single-level call fails, the engine believes
// the directory exists because we said the request succeeded, and the first
// file it writes there cannot be opened.
int Mkdir(const char* path, uint32_t) {
  if (!path || !*path) return -1;
  std::error_code ec;
  // Already there is success: mkdir -p semantics, because the caller wants the
  // directory to exist rather than to have been the one that made it.
  if (std::filesystem::is_directory(path, ec)) return 0;
  std::filesystem::create_directories(path, ec);
  return ec ? -1 : 0;
}
int Rmdir(const char* path) {
#if defined(_WIN32)
  return _rmdir(path);
#else
  return ::rmdir(path);
#endif
}
// rename and remove as POSIX has them (local, 2026-12-01). The CRT's rename fails when the target exists;
// POSIX replaces it in one step, which is what a "write a temp file, rename it over the old one" save relies on.
// POSIX remove deletes an empty directory as well as a file; the CRT's only does files.
int Rename(const char* from, const char* to) {
  if (!from || !to) return -1;
#if defined(_WIN32)
  if (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) return 0;
  errno = GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ? ENOENT : EACCES;
  return -1;
#else
  return ::rename(from, to);
#endif
}
int Remove(const char* path) {
  if (!path) return -1;
  std::error_code ec;
  if (std::filesystem::is_directory(path, ec)) return Rmdir(path);
#if defined(_WIN32)
  return _unlink(path);
#else
  return ::unlink(path);
#endif
}
int Chdir(const char* path) {
#if defined(_WIN32)
  return _chdir(path);
#else
  return ::chdir(path);
#endif
}
char* Getcwd(char* buf, uint64_t n) {
#if defined(_WIN32)
  return _getcwd(buf, static_cast<int>(n));
#else
  return ::getcwd(buf, n);
#endif
}
int Ftruncate(int fd, int64_t len) {
#if defined(_WIN32)
  return _chsize_s(fd, len);
#else
  return ::ftruncate(fd, len);
#endif
}
int Truncate(const char* path, int64_t len) {
  int fd = Open(path, 1 /* O_WRONLY */);
  if (fd < 0) return -1;
  int r = Ftruncate(fd, len);
  Close(fd);
  return r;
}
int Dup2(int a, int b) {
#if defined(_WIN32)
  return _dup2(a, b);
#else
  return ::dup2(a, b);
#endif
}
int Fsync(int fd) {
#if defined(_WIN32)
  return _commit(fd);
#else
  return ::fsync(fd);
#endif
}
char* Realpath(const char* path, char* resolved) {
#if defined(_WIN32)
  return _fullpath(resolved, path, 260);
#else
  return ::realpath(path, resolved);
#endif
}

// Permission and ownership have no Windows counterpart worth emulating, and
// nothing in a game port depends on them succeeding.
int Chmod(const char*, uint32_t) { return 0; }
int Fchmod(int, uint32_t) { return 0; }
int Fchmodat(int, const char*, uint32_t, int) { return 0; }
int Fchown(int, uint32_t, uint32_t) { return 0; }
// fcntl was a stub returning success for everything, and that is the one
// answer it must not give. An HTTP stack opens a socket, sets O_NONBLOCK, and
// then connects expecting -1/EINPROGRESS and a writability wait. Reporting
// success while leaving the socket blocking makes connect return 0 instead,
// the stack sees a state its non-blocking path does not have, and it closes
// the socket and tries the next address -- forever, without ever sending a
// byte. From outside it looks exactly like a network that is down.
//
// Only the file-status flags are real, and only for sockets, because Winsock
// is the only thing here with a switch to throw. Windows cannot read the flag
// back, so F_GETFL answers from what we were last told.
constexpr int kGuestFGetfd = 1;
constexpr int kGuestFSetfd = 2;
constexpr int kGuestFGetfl = 3;
constexpr int kGuestFSetfl = 4;
constexpr int kGuestONonblock = 0x800;
constexpr int kGuestORdwr = 2;

bool SetNonblocking(int fd, bool on) {
#if defined(_WIN32)
  u_long mode = on ? 1 : 0;
  if (::ioctlsocket(static_cast<SOCKET>(fd), FIONBIO, &mode) != 0) {
    ShimNetErrno();
    return false;
  }
  std::lock_guard<std::mutex> g(g_nonblock_lock);
  if (on) g_nonblock.insert(fd);
  else g_nonblock.erase(fd);
  return true;
#else
  const int flags = ::fcntl(fd, F_GETFL, 0);
  return ::fcntl(fd, F_SETFL, on ? (flags | O_NONBLOCK)
                                 : (flags & ~O_NONBLOCK)) == 0;
#endif
}

int Fcntl(int fd, int cmd, ...) {
#if defined(_WIN32)
  if (cmd == kGuestFGetfl || cmd == kGuestFSetfl) {
    if (!IsSocket(fd)) return cmd == kGuestFGetfl ? kGuestORdwr : 0;
    if (cmd == kGuestFGetfl) {
      std::lock_guard<std::mutex> g(g_nonblock_lock);
      return kGuestORdwr | (g_nonblock.count(fd) ? kGuestONonblock : 0);
    }
    va_list ap;
    va_start(ap, cmd);
    const int flags = va_arg(ap, int);
    va_end(ap);
    return SetNonblocking(fd, (flags & kGuestONonblock) != 0) ? 0 : -1;
  }
  // F_GETFD/F_SETFD are close-on-exec, and nothing here execs.
  if (cmd == kGuestFGetfd || cmd == kGuestFSetfd) return 0;
#else
  (void)fd;
  (void)cmd;
#endif
  return 0;
}
int Utimes(const char*, const void*) { return 0; }
int Utimensat(int, const char*, const void*, int) { return 0; }
int64_t Pathconf(const char*, int) { return -1; }
int Statvfs(const char*, void* buf) {
  if (buf) memset(buf, 0, 112);  // Linux arm64 struct statvfs
  return 0;
}
int Link(const char*, const char*) { return -1; }
int Symlink(const char*, const char*) { return -1; }
int64_t Readlink(const char*, char*, uint64_t) { return -1; }
int Pipe(int*) { return -1; }

// --- directories -----------------------------------------------------------
// The guest gets an opaque DIR* and a dirent laid out its way, so the host's
// own dirent never reaches it.

struct GuestDir {
#if defined(_WIN32)
  HANDLE find = INVALID_HANDLE_VALUE;
  WIN32_FIND_DATAA data{};
  bool pending = false;
#else
  DIR* dir = nullptr;
#endif
  GuestDirent entry{};
};

void* Opendir(const char* path) {
  if (!path || !*path) return nullptr;
  path = MapGuestPath(path);
  auto* d = new GuestDir();
#if defined(_WIN32)
  std::string pattern(path);
  while (!pattern.empty() &&
         (pattern.back() == '/' || pattern.back() == '\\'))
    pattern.pop_back();
  pattern += "\\*";
  d->find = FindFirstFileA(pattern.c_str(), &d->data);
  if (d->find == INVALID_HANDLE_VALUE) {
    TraceFile("opendir", path, false);
    delete d;
    return nullptr;
  }
  d->pending = true;
  TraceFile("opendir", path, true);
#else
  d->dir = ::opendir(path);
  if (!d->dir) {
    delete d;
    return nullptr;
  }
#endif
  return d;
}

void* Readdir(void* handle) {
  auto* d = static_cast<GuestDir*>(handle);
  if (!d) return nullptr;
#if defined(_WIN32)
  if (d->pending)
    d->pending = false;
  else if (!FindNextFileA(d->find, &d->data))
    return nullptr;
  const char* name = d->data.cFileName;
  d->entry.d_type = (d->data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                        ? kGuestDtDir
                        : kGuestDtReg;
#else
  struct dirent* e = ::readdir(d->dir);
  if (!e) return nullptr;
  const char* name = e->d_name;
  d->entry.d_type = e->d_type;
#endif
  size_t n = strlen(name);
  if (n >= sizeof(d->entry.d_name)) n = sizeof(d->entry.d_name) - 1;
  memcpy(d->entry.d_name, name, n);
  d->entry.d_name[n] = '\0';
  d->entry.d_reclen = static_cast<uint16_t>(sizeof(GuestDirent));
  return &d->entry;
}

int Closedir(void* handle) {
  auto* d = static_cast<GuestDir*>(handle);
  if (!d) return -1;
#if defined(_WIN32)
  if (d->find != INVALID_HANDLE_VALUE) FindClose(d->find);
#else
  if (d->dir) ::closedir(d->dir);
#endif
  delete d;
  return 0;
}

// --- memory ----------------------------------------------------------------
// ponytail: a file mapping is read into freshly allocated memory rather than
// mapped. Correct for the read-only asset loading this is used for, and wrong
// for MAP_SHARED writeback, which nothing here does. Revisit if a title
// actually shares a mapping.

constexpr int kGuestMapAnonymous = 0x20;
void* const kMapFailed = reinterpret_cast<void*>(-1);

void* Mmap(void* /*addr*/, uint64_t length, int /*prot*/, int flags, int fd,
           int64_t offset) {
#if defined(_WIN32)
  void* p = VirtualAlloc(nullptr, length, MEM_RESERVE | MEM_COMMIT,
                         PAGE_READWRITE);
#else
  void* p = mmap(nullptr, length, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (p == MAP_FAILED) p = nullptr;
#endif
  if (!p) return kMapFailed;
  if (getenv("ARC_TRACE_MEM"))
    fprintf(stderr, "[mem] mmap %p %llu %s\n", p, static_cast<unsigned long long>(length),
            (flags & kGuestMapAnonymous) ? "anon" : "file");
  if (!(flags & kGuestMapAnonymous) && fd >= 0) {
    Lseek(fd, offset, 0 /* SEEK_SET */);
    uint64_t got = 0;
    while (got < length) {
      int64_t n = Read(fd, static_cast<char*>(p) + got, length - got);
      if (n <= 0) break;
      got += static_cast<uint64_t>(n);
    }
  }
  return p;
}

int Munmap(void* addr, uint64_t length) {
#if defined(_WIN32)
  const bool ok = VirtualFree(addr, 0, MEM_RELEASE) != 0;
  if (getenv("ARC_TRACE_MEM"))
    fprintf(stderr, "[mem] munmap %p %llu %s\n", addr, static_cast<unsigned long long>(length),
            ok ? "ok" : "FAILED");
  return ok ? 0 : -1;
#else
  return munmap(addr, 0);
#endif
}

int Mprotect(void*, uint64_t, int) { return 0; }
void* Mremap(void*, uint64_t, uint64_t, int, ...) { return kMapFailed; }
int Madvise(void*, uint64_t, int) { return 0; }
int Mlock(const void*, uint64_t) { return 0; }
int Getpagesize() { return 4096; }

int PosixMemalign(void** out, uint64_t alignment, uint64_t size) {
#if defined(_WIN32)
  *out = _aligned_malloc(size, alignment);
  // The guest releases this with free(); ArcFree looks it up and uses _aligned_free (local, 2026-11-30).
  if (*out) ShimNoteAligned(*out, static_cast<size_t>(size));
#else
  if (posix_memalign(out, alignment, size) != 0) *out = nullptr;
#endif
  return *out ? 0 : 12 /* ENOMEM */;
}

struct Entry {
  const char* name;
  void* fn;
};

#define E(sym, fn) {sym, reinterpret_cast<void*>(&fn)}
const Entry kTable[] = {
    E("fopen", Fopen),        E("fopen64", Fopen),
    E("freopen", Freopen),    E("freopen64", Freopen),
    E("open", Open),          E("__open_2", Open2),
    E("close", Close),        E("read", Read),
    E("__read_chk", ReadChk), E("write", Write),
    E("lseek", Lseek),        E("lseek64", Lseek),
    E("stat", Stat),          E("lstat", Lstat),
    E("fstat", Fstat),        E("access", Access),
    E("mkdir", Mkdir),        E("rmdir", Rmdir),
    E("rename", Rename),      E("remove", Remove),
    E("chdir", Chdir),        E("getcwd", Getcwd),
    E("ftruncate", Ftruncate), E("truncate", Truncate),
    E("dup2", Dup2),          E("fsync", Fsync),
    E("realpath", Realpath),  E("chmod", Chmod),
    E("fchmod", Fchmod),      E("fchmodat", Fchmodat),
    E("fchown", Fchown),      E("fcntl", Fcntl),
    E("utimes", Utimes),      E("utimensat", Utimensat),
    E("pathconf", Pathconf),  E("statvfs", Statvfs),
    E("link", Link),          E("symlink", Symlink),
    E("readlink", Readlink),  E("pipe", Pipe),

    E("opendir", Opendir),    E("readdir", Readdir),
    E("closedir", Closedir),

    E("mmap", Mmap),          E("munmap", Munmap),
    E("mprotect", Mprotect),  E("mremap", Mremap),
    E("madvise", Madvise),    E("mlock", Mlock),
    E("getpagesize", Getpagesize),
    E("posix_memalign", PosixMemalign),
};
#undef E

}  // namespace

// The same entropy the /dev/urandom stand-in uses, for callers outside this
// file: the syscall shim needs it for getrandom by number.
void ShimFillRandom(void* buf, size_t n) { FillRandom(buf, n); }

// A file opened by a guest path the way the game's own fopen opens it (path map, overlay, binary mode), for host
// code that writes a file the game reads back (the town portrait's tiles, shim.cpp ShimSaveFramePng).
FILE* ShimFopenGuest(const char* path, const char* mode) { return Fopen(path, mode); }

uint64_t ShimResolveFile(const char* name) {
  for (const Entry& e : kTable)
    if (strcmp(e.name, name) == 0) return reinterpret_cast<uint64_t>(e.fn);
  return 0;
}

size_t ShimFileCount() { return sizeof(kTable) / sizeof(kTable[0]); }

}  // namespace arc
