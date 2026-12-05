#pragma once

/*!
 * Mod / texture-pack file overlay (AI-assisted).
 *
 * An overlay root is a folder laid out like the game's data/ folder but holding only the
 * files a mod or texture pack changes or adds, e.g.
 *   sdmc:/switch/jak2/mods/<id>/out/jak2/iso/GAME.CGO
 *   sdmc:/switch/jak2/texpacks/<id>/out/jak2/fr3/ctysluma.fr3
 * Roots are ordered, highest priority first. A data file is taken from the first root that
 * has it, else from data/ as before.
 *
 * set_roots() scans the roots' out/ folders once and keeps a table, so resolve() never touches
 * the file system (fsdev is not thread-safe on Switch; the overlord/loader threads resolve
 * paths). Call it on the main thread after file_util::setup_project_path() and before any game
 * thread starts. With no roots (vanilla) resolve() returns its argument unchanged.
 *
 * Platform-neutral: no Switch API, so it is unit-tested on the host.
 */

#include <string>
#include <vector>

#include "common/util/FileUtil.h"

namespace mod_overlay {

// Replaces the overlay roots (highest priority first). `data_root` = the game's data/ folder
// (file_util::get_jak_project_dir()). Missing roots are skipped. Returns the number of files
// found across all roots.
size_t set_roots(const fs::path& data_root, const std::vector<fs::path>& roots);
void clear();
bool active();

// `path` = a file under data_root. Returns the overlay copy when a root has one, else `path`.
fs::path resolve(const fs::path& path);
std::string resolve(const std::string& path);

// File names (not paths) that the roots add or replace directly inside `rel_dir` (relative
// to data_root, e.g. "out/jak2/iso"), deduplicated, in no particular order. Used to merge
// directory listings so a mod can add new files (levels, DGOs).
std::vector<std::string> files_in(const std::string& rel_dir);

// Case-insensitive file name comparison (portable strcasecmp).
bool same_name(const std::string& a, const std::string& b);

}  // namespace mod_overlay
