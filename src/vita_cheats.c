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

#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#ifdef __vita__
#include <stdio.h>
#include "vita_load_prof.h"
#endif

extern struct Stobj stobjs[144];
extern void __real_g_call_maybe_sets_number_of_starting_monkeys(struct Ball *);
extern void __real_g_maybe_sets_number_of_starting_monkeys(struct Ball *);
extern int __real_fn_1_16D3E0(void);

static int uses_lives(void)
{
    return modeCtrl.gameType == GAMETYPE_MAIN_NORMAL || modeCtrl.gameType == 14;
}

static void log_cheat(const char *action, int value, const struct Ball *ball)
{
#ifdef __vita__
    if (!smbita_load_prof_enabled) return;
    char line[160];
    const int n = snprintf(line, sizeof line,
        "VITA_CHEAT action=%s value=%d stage=%d timer=%d pos=%.3f/%.3f/%.3f yvel=%.3f",
        action, value, current_stage_id, mode_info.timerCurr,
        ball ? ball->pos.x : 0.0f, ball ? ball->pos.y : 0.0f, ball ? ball->pos.z : 0.0f,
        ball ? ball->vel.y : 0.0f);
    if (n > 0 && (size_t)n < sizeof line) smbita_frame_log_submit(line, (size_t)n);
#else
    (void)action;
    (void)value;
    (void)ball;
#endif
}

void __wrap_g_call_maybe_sets_number_of_starting_monkeys(struct Ball *ball)
{
    __real_g_call_maybe_sets_number_of_starting_monkeys(ball);
    if (uses_lives() && smbita_cheat_enabled(SMBITA_LIVES_99)) {
        ball->unk2 = 99;
        log_cheat("starting-lives", ball->unk2, NULL);
    }
}

void __wrap_g_maybe_sets_number_of_starting_monkeys(struct Ball *ball)
{
    __real_g_maybe_sets_number_of_starting_monkeys(ball);
    if (uses_lives() && smbita_cheat_enabled(SMBITA_LIVES_99)) {
        ball->unk2 = 99;
        log_cheat("starting-lives", ball->unk2, NULL);
    }
}

int __wrap_fn_1_16D3E0(void)
{
    if (modeCtrl.gameType == GAMETYPE_MAIN_NORMAL && smbita_cheat_enabled(SMBITA_CONTINUES_99)) {
        const int remaining = mode_info.continuesUsed < 99 ? 99 - mode_info.continuesUsed : 0;
        log_cheat("continues-remaining", remaining, NULL);
        return remaining;
    }
    return __real_fn_1_16D3E0();
}

struct ValueRange { size_t start, end; };
#define BEFORE(T, stop) {0, offsetof(struct T, stop)}
#define BETWEEN(T, first, stop) {offsetof(struct T, first), offsetof(struct T, stop)}
#define AFTER(T, first) {offsetof(struct T, first), sizeof(struct T)}
static const struct ValueRange ball_values[] = {
    BEFORE(Ball, ape), AFTER(Ball, unk108),
};
static const struct ValueRange item_values[] = {
    BEFORE(Item, modelLODs), BETWEEN(Item, pos, coliFunc),
    BETWEEN(Item, animGroupId, stageBanana), BETWEEN(Item, unk64, shadowModel), AFTER(Item, unk6C),
};
static const struct ValueRange object_values[] = {
    BEFORE(Stobj, coliFunc), BETWEEN(Stobj, unk3C, model),
    BETWEEN(Stobj, u_some_pos, extraData), AFTER(Stobj, unkA8),
};

static void copy_value_ranges(void *destination, const void *source,
                              const struct ValueRange *ranges, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        memcpy((unsigned char *)destination + ranges[i].start,
               (const unsigned char *)source + ranges[i].start, ranges[i].end - ranges[i].start);
}
#define COPY_VALUES(dst, src, ranges) copy_value_ranges(dst, src, ranges, sizeof ranges / sizeof *ranges)

struct GroupValues {
    unsigned char values[offsetof(struct ItemGroup, seesaw)];
    float seesaw_motion[3]; /* The native type-0 seesaw's angle, previous angle and angular velocity. */
    int has_seesaw;
};

struct SlotIdentity { s16 id, type, generation; };
struct PracticeState {
    s16 stage;
    unsigned player_index;
    unsigned char ball[sizeof(struct Ball)];
    struct Camera camera;
    struct World world;
    Vec gravity;
    struct ModeInfo info;
    s32 stage_frame;
    float stage_timer;
    u32 stage_flags;
    unsigned char items[256][sizeof(struct Item)];
    unsigned char objects[144][sizeof(struct Stobj)];
    struct SlotIdentity item_ids[256], object_ids[144];
    int item_count, next_free;
    s8 item_status[256], object_status[144];
    s16 next_item;
    unsigned group_count;
    struct GroupValues groups[];
};

static struct PracticeState *state;
static unsigned pressed, previous_buttons;

void smbita_cheats_clear_state(void)
{
    free(state);
    state = NULL;
    pressed = 0;
}

void smbita_cheats_input(unsigned buttons)
{
    pressed = buttons & ~previous_buttons;
    previous_buttons = buttons;
}

static struct Ball *playing_ball(void)
{
    if (modeCtrl.playerCount != 1 || !smbita_gameplay_input_active() ||
        main_mode_request != -1 || sub_mode_request != -1 ||
        (!uses_lives() && modeCtrl.gameType != GAMETYPE_MAIN_PRACTICE) ||
        !g_poolInfo.playerPool.statusList ||
        (mode_info.flags & (INFO_FLAG_FALLOUT | INFO_FLAG_GOAL | INFO_FLAG_TIMEOVER |
                            INFO_FLAG_REPLAY | INFO_FLAG_BONUS_CLEAR)))
        return NULL;
    for (unsigned index = 0; index < 4; ++index)
        if (g_poolInfo.playerPool.statusList[index] == 2 && balls[index].ape) return &balls[index];
    return NULL;
}

static void save_state(struct Ball *ball)
{
    if (!stagedef || !itemgroups || !current_world_info || stagedef->itemGroupCount <= 0 ||
        stagedef->itemGroupCount > 1024 || !g_poolInfo.itemPool.statusList ||
        !g_poolInfo.stobjPool.statusList || g_poolInfo.itemPool.capacity != 256 ||
        g_poolInfo.stobjPool.capacity != 144) return;
    const unsigned count = stagedef->itemGroupCount;
    struct PracticeState *next = calloc(1, sizeof *next + count * sizeof next->groups[0]);
    if (!next) return;
    next->stage = current_stage_id;
    next->player_index = ball - balls;
    COPY_VALUES(next->ball, ball, ball_values);
    next->camera = cameras[0];
    next->world = *current_world_info;
    next->gravity = g_gravity_dir;
    next->info = mode_info;
    next->stage_frame = g_some_frame_counter.frameCounter;
    next->stage_timer = g_some_frame_counter.timer;
    next->stage_flags = g_some_frame_counter.flags;
    next->group_count = count;
    next->item_count = g_poolInfo.itemPool.count;
    next->next_free = g_poolInfo.itemPool.nextFree;
    next->next_item = g_next_item_id;
    memcpy(next->item_status, g_poolInfo.itemPool.statusList, sizeof next->item_status);
    memcpy(next->object_status, g_poolInfo.stobjPool.statusList, sizeof next->object_status);
    for (unsigned i = 0; i < count; ++i) {
        struct GroupValues *group = &next->groups[i];
        const struct Seesaw *seesaw = itemgroups[i].seesaw;
        memcpy(group->values, &itemgroups[i], sizeof group->values);
        group->has_seesaw = seesaw && seesaw->type == 0 && seesaw->state;
        if (group->has_seesaw) memcpy(group->seesaw_motion, seesaw->state, sizeof group->seesaw_motion);
    }
    for (unsigned i = 0; i < 256; ++i) {
        if (!next->item_status[i]) continue;
        next->item_ids[i] = (struct SlotIdentity){items[i].id, items[i].type, items[i].unk2};
        COPY_VALUES(next->items[i], &items[i], item_values);
    }
    for (unsigned i = 0; i < 144; ++i) {
        if (!next->object_status[i]) continue;
        next->object_ids[i] = (struct SlotIdentity){stobjs[i].id, stobjs[i].type, stobjs[i].unk2};
        COPY_VALUES(next->objects[i], &stobjs[i], object_values);
    }
    free(state);
    state = next;
    log_cheat("save", 1, ball);
}

static void restore_state(struct Ball *ball)
{
    if (!state || state->stage != current_stage_id || state->player_index != (unsigned)(ball - balls) ||
        !stagedef || state->group_count != (unsigned)stagedef->itemGroupCount ||
        !itemgroups || !current_world_info || !g_poolInfo.itemPool.statusList ||
        !g_poolInfo.stobjPool.statusList || g_poolInfo.itemPool.capacity != 256 ||
        g_poolInfo.stobjPool.capacity != 144) return;
    for (unsigned i = 0; i < 256; ++i) {
        if (!state->item_status[i]) continue;
        const struct SlotIdentity *id = &state->item_ids[i];
        /* Collected bananas keep their stage-owned references in the same slot.
         * Refuse to restore a recycled slot before touching any game state. */
        if (id->id != items[i].id || id->type != items[i].type || id->generation != items[i].unk2)
            return;
    }

    const s16 continues = mode_info.continuesUsed;
    COPY_VALUES(ball, state->ball, ball_values);
    cameras[0] = state->camera;
    *current_world_info = state->world;
    g_gravity_dir = state->gravity;
    mode_info = state->info;
    mode_info.continuesUsed = continues;
    g_some_frame_counter.frameCounter = state->stage_frame;
    g_some_frame_counter.timer = state->stage_timer;
    g_some_frame_counter.flags = state->stage_flags;
    for (unsigned i = 0; i < state->group_count; ++i) {
        const struct GroupValues *group = &state->groups[i];
        const struct Seesaw *seesaw = itemgroups[i].seesaw;
        memcpy(&itemgroups[i], group->values, sizeof group->values);
        if (group->has_seesaw && seesaw && seesaw->type == 0 && seesaw->state)
            memcpy(seesaw->state, group->seesaw_motion, sizeof group->seesaw_motion);
    }
    g_poolInfo.itemPool.count = state->item_count;
    g_poolInfo.itemPool.nextFree = state->next_free;
    g_next_item_id = state->next_item;
    for (unsigned i = 0; i < 256; ++i)
        if (state->item_status[i]) COPY_VALUES(&items[i], state->items[i], item_values);
    memcpy(g_poolInfo.itemPool.statusList, state->item_status, sizeof state->item_status);
    for (unsigned i = 0; i < sizeof state->object_status; ++i) {
        /* Extra data can be owned by an object. Restore only stable live objects. */
        const struct SlotIdentity *id = &state->object_ids[i];
        if (state->object_status[i] && g_poolInfo.stobjPool.statusList[i] &&
            stobjs[i].type == id->type && stobjs[i].id == id->id && stobjs[i].unk2 == id->generation)
            COPY_VALUES(&stobjs[i], state->objects[i], object_values);
    }
    log_cheat("restore", 1, ball);
}

void smbita_cheats_step(void)
{
    const unsigned buttons = pressed;
    pressed = 0;
    if (!(buttons & (SMB_PAD_SQUARE | SMB_PAD_LEFT | SMB_PAD_RIGHT))) return;
    struct Ball *ball = playing_ball();
    if (!ball) return;
    if (smbita_cheat_enabled(SMBITA_PRACTICE_STATE)) {
        if (buttons & SMB_PAD_LEFT) save_state(ball);
        else if (buttons & SMB_PAD_RIGHT) restore_state(ball);
    }
    if ((buttons & SMB_PAD_SQUARE) && smbita_cheat_enabled(SMBITA_MOONJUMP)) {
        if (ball->vel.y < 0.48f) {
            ball->vel.y = 0.48f;
            log_cheat("moonjump", 1, ball);
        }
    }
}
