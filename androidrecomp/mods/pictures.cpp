// pictures.cpp -- the port's own pictures (mods\art), kept in a package of their own (local, 2026-12-10).
//
// The pictures (the store bar's round ends and arrow, the HUD zoom bar) used to be found only in the modded copy of
// the game's scripts package. When the server sends new scripts during a start, the game opens the package from the
// plain index it has just checked and keeps it like that for the session, so those names did not exist until the next
// start: every event would have taken the round ends away once (Nick, 2026-12-10). Now tools\mod_scripts.py --pictures
// writes them to mods\art\pictures (0 the index, 1 the archive, no game content), and the port opens that folder with
// the game's own routine, 0x7136f4(file manager, parent folder, package folder, 0), as every content package is opened. A name
// that another package already has stays that package's. The routine keeps opened packages, so asking again is cheap
// and puts the names back if the game has cleared its table of files meanwhile (0x713630).
// ARC_PORT_PICTURES=0: off; a path: that folder. CODE-MAP "The port's picture package".

#include <windows.h>

#include <cstdint>
#include <string>

#include "game.h"
#include "mods_internal.h"

namespace mods {

using namespace game;

namespace {

constexpr uint64_t kFileManager = 0x1adfd60;  // the file manager, 0 until something asks for it
constexpr uint64_t kOpenPackage = 0x7136f4;   // (manager, parent folder, package folder, expected files or 0): 1 when opened

bool HasFile(const std::string& path) {
  const DWORD a = GetFileAttributesA(path.c_str());
  return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// mods\art\pictures beside the program's folder or up to three folders above it (stable\, androidrecomp\build-opt\).
std::string FindFolder() {
  const char* set = Setting("ARC_PORT_PICTURES");
  std::string found;
  if (set && *set) {
    if (set[0] == '0' && !set[1]) return found;
    found = set;
  } else {
    char exe[MAX_PATH] = "";
    GetModuleFileNameA(nullptr, exe, sizeof exe);
    std::string dir(exe);
    for (int up = 0; up < 4 && found.empty(); ++up) {
      const size_t cut = dir.find_last_of("\\/");
      if (cut == std::string::npos) break;
      dir.resize(cut);
      if (HasFile(dir + "\\mods\\art\\pictures\\0")) found = dir + "\\mods\\art\\pictures";
    }
  }
  for (char& c : found)
    if (c == '\\') c = '/';
  if (found.empty() || !HasFile(found + "/0") || !HasFile(found + "/1")) {
    Log("[mods] port pictures: no package found, only the scripts package has them\n");
    return std::string();
  }
  return found;
}

}  // namespace

namespace detail {

void PortPictures() {
  static const std::string folder = FindFolder();
  if (folder.empty()) return;
  const uint64_t manager = Ptr(At(kFileManager));
  if (!manager) return;
  static const size_t cut = folder.find_last_of('/');
  static const std::string parent = folder.substr(0, cut), package = folder.substr(cut + 1);
  const bool ok = Call(kOpenPackage, {manager, Addr(parent.c_str()), Addr(package.c_str()), 0}).x0 & 1;
  static int said = -1;
  if (said != static_cast<int>(ok)) Log("[mods] port pictures: %s %s\n", folder.c_str(), ok ? "opened" : "NOT opened");
  said = ok;
}

}  // namespace detail
}  // namespace mods
