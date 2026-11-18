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
  s.loading = true;
  shot("-loading.png");
  return 0;
}
