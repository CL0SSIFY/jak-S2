#pragma once

/*!
 * @file runtime.h
 * Setup and launcher for the runtime.
 */

#include <thread>

#include "common/common_types.h"
#include "common/versions/versions.h"

#include "game/common/game_common_types.h"
#include "game/kernel/common/kboot.h"
#include "system/background_worker.h"

extern u8* g_ee_main_mem;
// executable view of g_ee_main_mem for GOAL calls
extern u8* g_ee_main_mem_exec;
#if defined(__SWITCH2__)
// Switch 2 / kaiHEN (AI-assisted): g_ee_main_mem is a staging copy, not an alias of
// g_ee_main_mem_exec. Copies [goal_addr, goal_addr + size) of freshly written code to the
// executable mapping and invalidates the calling thread's icache for it. See runtime.cpp.
void switch2_jit_publish(u32 goal_addr, u32 size);
#endif
extern GameVersion g_game_version;
extern BackgroundWorker g_background_worker;
extern int g_server_port;

RuntimeExitStatus exec_runtime(GameLaunchOptions game_options, int argc, const char** argv);

extern std::thread::id g_main_thread_id;
