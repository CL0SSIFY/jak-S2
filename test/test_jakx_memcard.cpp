// Jak X save list kept in memory (AI-assisted): it must stay right after every save, and must not
// read the disk on each call. Works on a temporary folder only.
#include <algorithm>
#include <cstring>
#include <fstream>
#include <thread>
#include <vector>

#include "common/util/FileUtil.h"

#include "game/kernel/jakx/kmemcard.h"
#include "game/runtime.h"

#include "gtest/gtest.h"

using namespace jakx;

namespace {
constexpr u32 kInfo = 0x1000, kData = 0x2000, kSummary = 0xa000, kLoaded = 0xb000;
constexpr int kSaveSize = 0x6400;

class JakXMemcard : public ::testing::Test {
 protected:
  void SetUp() override {
    m_root = fs::temp_directory_path() / "jakx-memcard-test";
    fs::remove_all(m_root);
    fs::create_directories(m_root);
    file_util::override_user_config_dir(m_root, true);
    m_dir = file_util::get_user_memcard_dir(GameVersion::JakX) / "BASCUS-97429JakXSave";
    ASSERT_EQ(m_dir.string().rfind(m_root.string(), 0), 0u);
    m_old_mem = g_ee_main_mem;
    m_mem.resize(0x20000);
    g_ee_main_mem = m_mem.data();
    kmemcard_init_globals();
  }
  void TearDown() override {
    kmemcard_init_globals();
    g_ee_main_mem = m_old_mem;
    file_util::override_user_config_dir({}, false);
    fs::remove_all(m_root);
  }
  McSlotInfo status() {
    MC_get_status(0, Ptr<McSlotInfo>(kInfo));
    return *Ptr<McSlotInfo>(kInfo).c();
  }
  u32 save(int slot, u8 value) {
    memset(m_mem.data() + kData, value, kSaveSize);
    memset(m_mem.data() + kSummary, value, MC_SUMMARY_SIZE);
    EXPECT_EQ(MC_save(0, slot, Ptr<u8>(kData), Ptr<u8>(kSummary)), 1u);
    MC_run();
    return MC_check_result();
  }
  u32 load(int slot) {
    memset(m_mem.data() + kLoaded, 0, kSaveSize);
    EXPECT_EQ(MC_load(0, slot, Ptr<u8>(kLoaded)), 1u);
    MC_run();
    return MC_check_result();
  }
  std::vector<fs::path> saves(int slot) {
    std::vector<fs::path> out;
    for (const auto& e : fs::directory_iterator(m_dir)) {
      const auto n = e.path().filename().string();
      if (n.size() == 20 && n.rfind("save", 0) == 0 && n[6] == '0' + slot) {
        out.push_back(e.path());
      }
    }
    return out;
  }
  fs::path m_root, m_dir;
  std::vector<u8> m_mem;
  u8* m_old_mem = nullptr;
};
}  // namespace

TEST_F(JakXMemcard, ListFollowsEverySave) {
  EXPECT_EQ(status().files[0].present, 0u);  // no folder yet
  const u32 ok = save(0, 11);
  for (int round = 0; round < 12; round++) {
    const int slot = round % MC_NUM_SLOTS;
    ASSERT_EQ(save(slot, (u8)(20 + round)), ok);
    const auto info = status();
    ASSERT_EQ(info.last_file, slot);
    ASSERT_EQ(info.files[slot].present, 1u);
    ASSERT_EQ(info.files[slot].summary[5], 20 + round);
    ASSERT_EQ(load(slot), ok);
    ASSERT_EQ(m_mem[kLoaded + 100], 20 + round);
    // a fresh start reads the card again and must see the same list
    kmemcard_init_globals();
    const auto fresh = status();
    ASSERT_EQ(memcmp(fresh.files, info.files, sizeof(info.files)), 0);
  }
}

TEST_F(JakXMemcard, ListIsNotReadFromDiskEveryCall) {
  const u32 ok = save(1, 42);
  ASSERT_EQ(status().files[1].present, 1u);
  for (const auto& p : saves(1)) {
    fs::remove(p);
  }
  EXPECT_EQ(status().files[1].present, 1u);  // from memory
  EXPECT_NE(load(1), ok);                    // loading still looks at the card
  ASSERT_EQ(save(2, 43), ok);
  EXPECT_EQ(status().files[1].present, 0u);  // a save refreshes the list
  EXPECT_EQ(status().files[2].present, 1u);
}

TEST_F(JakXMemcard, DamagedSaveIsRetried) {
  ASSERT_EQ(save(3, 50), save(3, 51));
  std::vector<fs::path> files = saves(3);
  for (const auto& p : files) {
    fs::copy_file(p, m_root / p.filename());
    std::ofstream(p.string(), std::ios::binary | std::ios::trunc) << "x";
  }
  kmemcard_init_globals();
  EXPECT_EQ(status().files[3].present, 0u);
  for (const auto& p : files) {
    fs::copy_file(m_root / p.filename(), p, fs::copy_options::overwrite_existing);
  }
  EXPECT_EQ(status().files[3].present, 0u);
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  EXPECT_EQ(status().files[3].present, 1u);
}
