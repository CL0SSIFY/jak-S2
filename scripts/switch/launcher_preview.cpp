// Host preview of the multi-game launcher screen (AI-assisted). Build + run:
//   g++ -std=c++17 -O2 -DLAUNCHER_UI_PREVIEW -I. scripts/switch/launcher_preview.cpp game/switch/launcher_ui.cpp
//       -o /tmp/launcher_preview && /tmp/launcher_preview <covers-dir|-> <out-prefix>
// Writes <out-prefix>-sel0.png, -sel1.png, -loading.png.
#include <cstdio>
#include <string>
#include <vector>

#include "game/switch/launcher_ui.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include "third-party/stb_image/stb_image_write.h"

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <covers-dir|-> <out-prefix>\n", argv[0]);
    return 2;
  }
  const std::string covers = argv[1];
  if (!launcher::init(covers == "-" ? nullptr : covers.c_str())) {
    std::fprintf(stderr, "init failed\n");
    return 1;
  }
  std::vector<uint32_t> fb(launcher::kScreenW * launcher::kScreenH);
  launcher::State s;
  s.installed[0] = s.installed[1] = true;
  s.installed[2] = false;
  s.installed[3] = true;
  auto shot = [&](const char* suffix) {
    std::string p = std::string(argv[2]) + suffix;
    launcher::draw(fb.data(), launcher::kScreenW, s);
    stbi_write_png(p.c_str(), launcher::kScreenW, launcher::kScreenH, 4, fb.data(),
                   launcher::kScreenW * 4);
    std::printf("%s\n", p.c_str());
  };
  s.selected = 0;
  shot("-sel0.png");
  s.selected = 1;
  shot("-sel1.png");
  s.selected = 3;
  shot("-sel3.png");
  s.selected = 1;
  s.loading = true;
  shot("-loading.png");
  s.loading = false;

  // Mods (AI-assisted): status line + the per-game mods menu with sample entries.
  s.selected = 1;
  s.status[1] = "Mod: Jak II Randomizer  \xC2\xB7  2 texture packs";
  shot("-status.png");
  s.menu.open = true;
  s.menu.mods = {
      {"Vanilla", "", "Play the game as it shipped, with your normal saves.", false},
      {"Jak II Randomizer", "v0.9.2  \xC2\xB7  by randomizer-team",
       "Shuffles missions, weapon unlocks and secrets. Every new save gets its own seed, so "
       "no two runs are the same.",
       true},
      {"Zero Gravity Mar - an extremely long mod name that will need cutting off", "v1.0",
       "", false},
  };
  s.menu.packs = {
      {"HD Haven City", "v2.1  \xC2\xB7  by someone", "Sharper city textures.", true},
      {"Classic Daxter skin", "", "Daxter as he looked in the first game.", true},
      {"Crispy UI fonts", "v1.0", "", false},
  };
  s.menu.cursor = 1;
  shot("-mods.png");
  s.menu.cursor = 4;
  shot("-mods-pack.png");
  s.menu.mods.resize(1);
  s.menu.mods[0].on = true;
  s.menu.packs.clear();
  s.menu.cursor = 0;
  shot("-mods-empty.png");
  return 0;
}
