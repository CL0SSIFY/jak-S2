// Mod / texture-pack overlay (AI-assisted): priority, case-insensitive lookup, new files.
#include <fstream>

#include "common/util/FileUtil.h"
#include "common/util/mod_overlay.h"

#include "gtest/gtest.h"

namespace {
void touch(const fs::path& p) {
  fs::create_directories(p.parent_path());
  std::ofstream(p) << "x";
}
}  // namespace

TEST(ModOverlay, PriorityCaseAndNewFiles) {
  const fs::path base = fs::temp_directory_path() / "mod_overlay_test";
  fs::remove_all(base);
  const fs::path data = base / "data", mod = base / "mods" / "m", pack = base / "texpacks" / "p";
  touch(data / "out/jak2/iso/GAME.CGO");
  touch(data / "out/jak2/fr3/ctysluma.fr3");
  touch(mod / "out/jak2/iso/game.cgo");      // replaces, other case
  touch(mod / "out/jak2/iso/NEWLEV.DGO");    // new file
  touch(mod / "out/jak2/fr3/ctysluma.fr3");  // mod beats the pack
  touch(pack / "out/jak2/fr3/ctysluma.fr3");
  touch(pack / "out/jak2/fr3/ctyslumb.fr3");
  touch(mod / "OpenGOAL/jak2/saves/x.bin");  // outside out/: never an overlay file

  mod_overlay::clear();
  EXPECT_FALSE(mod_overlay::active());
  const std::string game = (data / "out/jak2/iso/GAME.CGO").string();
  EXPECT_EQ(mod_overlay::resolve(game), game);

  EXPECT_EQ(mod_overlay::set_roots(data, {mod, base / "missing", pack}), 4u);
  EXPECT_TRUE(mod_overlay::active());
  EXPECT_EQ(fs::path(mod_overlay::resolve(game)), mod / "out/jak2/iso/game.cgo");
  EXPECT_EQ(mod_overlay::resolve(data / "out/jak2/fr3/ctysluma.fr3"),
            mod / "out/jak2/fr3/ctysluma.fr3");
  EXPECT_EQ(mod_overlay::resolve(data / "out/jak2/fr3/ctyslumb.fr3"),
            pack / "out/jak2/fr3/ctyslumb.fr3");
  const fs::path untouched = data / "out/jak2/fr3/other.fr3";
  EXPECT_EQ(mod_overlay::resolve(untouched), untouched);
  EXPECT_EQ(mod_overlay::resolve(base / "elsewhere/GAME.CGO"), base / "elsewhere/GAME.CGO");

  auto iso = mod_overlay::files_in("out/jak2/iso");
  std::sort(iso.begin(), iso.end());
  ASSERT_EQ(iso.size(), 2u);
  EXPECT_EQ(iso[0], "NEWLEV.DGO");
  EXPECT_EQ(iso[1], "game.cgo");
  EXPECT_TRUE(mod_overlay::same_name("GAME.CGO", "game.cgo"));
  EXPECT_FALSE(mod_overlay::same_name("GAME.CGO", "GAME.DGO"));

  mod_overlay::clear();
  fs::remove_all(base);
}
