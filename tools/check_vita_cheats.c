#include "vita_cheats.h"
#include "vita_controls.h"
#include "ball.h"
#include "camera.h"
#include "item.h"
#include "mode.h"
#include "pool.h"
#include "stage.h"
#include "stobj.h"
#include "world.h"

#include <assert.h>
#include <stdio.h>

struct ModeControl modeCtrl;
struct ModeInfo mode_info;
s32 main_mode_request = -1, sub_mode_request = -1;
struct Ball balls[4];
struct Camera cameras[5];
struct PoolInfo g_poolInfo;
struct StageState g_some_frame_counter;
struct Item items[256];
struct Stobj stobjs[144];
s16 current_stage_id = 1, g_next_item_id;
Vec g_gravity_dir;

static struct StageDef stage = {.itemGroupCount = 1};
static struct ItemGroup groups[1];
static struct World world;
static struct Ape actor;
struct StageDef *stagedef = &stage;
struct ItemGroup *itemgroups = groups;
struct World *current_world_info = &world;
static int active = 1;
static unsigned cheats;

int smbita_gameplay_input_active(void) { return active; }
int smbita_cheat_enabled(enum SmbitaCheat cheat) { return !!(cheats & (1u << cheat)); }
void __real_g_call_maybe_sets_number_of_starting_monkeys(struct Ball *ball) { ball->unk2 = 3; }
void __real_g_maybe_sets_number_of_starting_monkeys(struct Ball *ball) { ball->unk2 = 3; }
int __real_fn_1_16D3E0(void) { return 5; }
void __wrap_g_call_maybe_sets_number_of_starting_monkeys(struct Ball *);
int __wrap_fn_1_16D3E0(void);

static void key(unsigned buttons)
{
    smbita_cheats_input(buttons);
    smbita_cheats_step();
}

int main(void)
{
    modeCtrl.gameType = GAMETYPE_MAIN_NORMAL;
    modeCtrl.playerCount = 1;
    g_poolInfo.playerPool = (struct PoolInfo_sub){4, 1, 1, g_poolInfo.playerBuf};
    g_poolInfo.itemPool = (struct PoolInfo_sub){256, 1, 1, g_poolInfo.itemBuf};
    g_poolInfo.stobjPool = (struct PoolInfo_sub){144, 1, 1, g_poolInfo.stobjBuf};
    g_poolInfo.playerBuf[0] = g_poolInfo.itemBuf[0] = g_poolInfo.stobjBuf[0] = 2;
    balls[0].ape = &actor;
    __wrap_g_call_maybe_sets_number_of_starting_monkeys(balls);
    assert(balls[0].unk2 == 3 && __wrap_fn_1_16D3E0() == 5);
    key(SMB_PAD_SQUARE);
    assert(balls[0].vel.y == 0);
    key(0);
    cheats = (1u << SMBITA_CHEAT_ROWS) - 1;
    __wrap_g_call_maybe_sets_number_of_starting_monkeys(balls);
    assert(balls[0].unk2 == 99 && __wrap_fn_1_16D3E0() == 99);
    mode_info.continuesUsed = 1;
    assert(__wrap_fn_1_16D3E0() == 98);
    key(SMB_PAD_SQUARE);
    assert(balls[0].vel.y > 0);
    balls[0].vel.y = 0;
    key(SMB_PAD_SQUARE);
    assert(balls[0].vel.y == 0);
    key(0);
    active = 0;
    key(SMB_PAD_SQUARE);
    assert(balls[0].vel.y == 0);
    active = 1;
    key(0);
    mode_info.flags = INFO_FLAG_GOAL;
    key(SMB_PAD_SQUARE);
    assert(balls[0].vel.y == 0);
    mode_info.flags = 0;
    balls[0].pos.x = 12;
    mode_info.timerCurr = 2400;
    groups[0].animFrame = 30;
    items[0].state = 1;
    items[0].modelLODs = &stage;
    stobjs[0].state = 4;
    stobjs[0].extraData = &stage;
    key(SMB_PAD_LEFT);
    balls[0].pos.x = 99;
    mode_info.timerCurr = 1;
    groups[0].animFrame = 2;
    g_poolInfo.itemBuf[0] = 0;
    items[0].state = 9;
    items[0].modelLODs = &world;
    stobjs[0].state = 6;
    stobjs[0].extraData = &world;
    key(SMB_PAD_RIGHT);
    assert(balls[0].pos.x == 12 && mode_info.timerCurr == 2400 && groups[0].animFrame == 30);
    assert(g_poolInfo.itemBuf[0] == 2 && items[0].state == 1 && items[0].modelLODs == &world);
    assert(stobjs[0].state == 4 && stobjs[0].extraData == &world);
    key(0);
    balls[0].pos.x = 20;
    ++items[0].unk2;
    key(SMB_PAD_RIGHT);
    assert(balls[0].pos.x == 20);
    --items[0].unk2;
    key(0);
    smbita_cheats_clear_state();
    key(SMB_PAD_RIGHT);
    assert(balls[0].pos.x == 20);
    puts("Cheats default off; jump edge and play guards; gameplay restore preserves live pointers and rejects stale slots.");
}
