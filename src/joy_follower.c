#include "global.h"
#include "constants/maps.h"
#include "constants/species.h"
#include "event_data.h"
#include "event_object_movement.h"
#include "field_player_avatar.h"
#include "field_weather.h"
#include "fieldmap.h"
#include "joy_follower.h"
#include "metatile_behavior.h"
#include "palette.h"
#include "pokemon.h"
#include "script.h"
#include "sprite.h"

#define JOY_FOLLOW_DISTANCE 16
#define JOY_FOLLOW_PALETTE_TAG 0x6A71

static const u32 sJoyFollowerTiles[] = INCBIN_U32("graphics/pokemon/joy/follower.4bpp");
static const u16 sJoyFollowerPalette[] = INCBIN_U16("graphics/pokemon/joy/normal.gbapal");
static const struct SpritePalette sJoyPalette = {sJoyFollowerPalette, JOY_FOLLOW_PALETTE_TAG};

#define JOY_FRAME(index) {(const u8 *) &sJoyFollowerTiles[(index) * 32], 128}
static const struct SpriteFrameImage sJoyFrames[] =
{
    JOY_FRAME(0), JOY_FRAME(1), JOY_FRAME(2),
    JOY_FRAME(3), JOY_FRAME(4), JOY_FRAME(5),
    JOY_FRAME(6), JOY_FRAME(7), JOY_FRAME(8),
    JOY_FRAME(9), JOY_FRAME(10), JOY_FRAME(11),
};
#undef JOY_FRAME

#define JOY_IDLE(frame) {ANIMCMD_FRAME(frame, 1), ANIMCMD_END}
#define JOY_WALK(frame) {ANIMCMD_FRAME((frame) + 1, 6), ANIMCMD_FRAME(frame, 4), ANIMCMD_FRAME((frame) + 2, 6), ANIMCMD_FRAME(frame, 4), ANIMCMD_JUMP(0)}
static const union AnimCmd sJoyIdleAnims[][2] =
{
    JOY_IDLE(0), JOY_IDLE(3), JOY_IDLE(6), JOY_IDLE(9),
};
static const union AnimCmd sJoyWalkAnims[][5] =
{
    JOY_WALK(0), JOY_WALK(3), JOY_WALK(6), JOY_WALK(9),
};
#undef JOY_IDLE
#undef JOY_WALK

static const union AnimCmd *const sJoyAnims[] =
{
    sJoyIdleAnims[0], sJoyIdleAnims[1], sJoyIdleAnims[2], sJoyIdleAnims[3],
    sJoyWalkAnims[0], sJoyWalkAnims[1], sJoyWalkAnims[2], sJoyWalkAnims[3],
};

static const struct OamData sJoyOam =
{
    .size = 1,
    .priority = 2,
};

static const struct SpriteTemplate sJoyTemplate =
{
    .tileTag = 0xFFFF,
    .paletteTag = JOY_FOLLOW_PALETTE_TAG,
    .oam = &sJoyOam,
    .anims = sJoyAnims,
    .images = sJoyFrames,
    .affineAnims = gDummySpriteAffineAnimTable,
    .callback = SpriteCallbackDummy,
};

// One sample per pixel keeps the spacing consistent when the player runs or turns.
static EWRAM_DATA struct Coords16 sJoyTrail[JOY_FOLLOW_DISTANCE + 1] = {0};
static EWRAM_DATA u8 sJoyTrailHead = 0;
static EWRAM_DATA u8 sJoySpriteId = MAX_SPRITES;
static EWRAM_DATA u16 sJoyMap = 0;

static bool8 CanFollowOnMap(u16 map)
{
    switch (map)
    {
    case MAP_LITTLEROOT_TOWN:
    case MAP_ROUTE101:
    case MAP_LITTLEROOT_TOWN_BRENDANS_HOUSE_1F:
    case MAP_LITTLEROOT_TOWN_BRENDANS_HOUSE_2F:
    case MAP_LITTLEROOT_TOWN_MAYS_HOUSE_1F:
    case MAP_LITTLEROOT_TOWN_MAYS_HOUSE_2F:
    case MAP_LITTLEROOT_TOWN_PROFESSOR_BIRCHS_LAB:
        return TRUE;
    default:
        return FALSE;
    }
}

static bool8 HasJoyInParty(void)
{
    u8 i;

    for (i = 0; i < PARTY_SIZE; i++)
    {
        if (GetMonData(&gPlayerParty[i], MON_DATA_SPECIES2, NULL) == SPECIES_JOY)
            return TRUE;
    }
    return FALSE;
}

static bool8 CanSpawnOnTile(s16 x, s16 y, u8 elevation)
{
    u8 i;

    if (x < MAP_OFFSET || x >= gMapHeader.mapLayout->width + MAP_OFFSET
     || y < MAP_OFFSET || y >= gMapHeader.mapLayout->height + MAP_OFFSET
     || MapGridGetCollisionAt(x, y)
     || !AreZCoordsCompatible(elevation, MapGridGetElevationAt(x, y))
     || MetatileBehavior_IsSurfableWaterOrUnderwater(MapGridGetMetatileBehaviorAt(x, y))
     || GetObjectEventIdByXYZ(x, y, elevation) != OBJECT_EVENTS_COUNT)
        return FALSE;

    for (i = 0; i < gMapHeader.events->warpCount; i++)
    {
        const struct WarpEvent *warp = &gMapHeader.events->warps[i];

        if (warp->x + MAP_OFFSET == x && warp->y + MAP_OFFSET == y)
            return FALSE;
    }
    return TRUE;
}

static bool8 SeedJoyTrail(struct Coords16 player, u8 facing, u8 elevation)
{
    u8 directions[] =
    {
        GetOppositeDirection(facing),
        facing <= DIR_NORTH ? DIR_WEST : DIR_SOUTH,
        facing <= DIR_NORTH ? DIR_EAST : DIR_NORTH,
        facing,
    };
    u8 i, step;

    if (player.x % 16 != 0 || player.y % 16 != 0)
        return FALSE;

    for (i = 0; i < ARRAY_COUNT(directions); i++)
    {
        s16 x = player.x / 16;
        s16 y = player.y / 16;
        s16 dx = 0;
        s16 dy = 0;

        MoveCoords(directions[i], &x, &y);
        if (!CanSpawnOnTile(x, y, elevation))
            continue;

        MoveCoords(directions[i], &dx, &dy);
        for (step = 0; step <= JOY_FOLLOW_DISTANCE; step++)
        {
            sJoyTrail[step].x = player.x + (JOY_FOLLOW_DISTANCE - step) * dx;
            sJoyTrail[step].y = player.y + (JOY_FOLLOW_DISTANCE - step) * dy;
        }
        sJoyTrailHead = JOY_FOLLOW_DISTANCE;
        return TRUE;
    }
    return FALSE;
}

static struct Sprite *GetJoySprite(void)
{
    if (sJoySpriteId < MAX_SPRITES
     && gSprites[sJoySpriteId].inUse
     && gSprites[sJoySpriteId].template == &sJoyTemplate)
        return &gSprites[sJoySpriteId];
    return NULL;
}

void UpdateJoyFollower(void)
{
    struct Sprite *joy = GetJoySprite();
    const struct Sprite *avatar;
    const struct ObjectEvent *playerEvent;
    struct Coords16 origin, player, oldJoy, position;
    u16 map = ((u8)gSaveBlock1.location.mapGroup << 8) | (u8)gSaveBlock1.location.mapNum;
    s16 dx, dy;
    u8 facing, anim;
    bool8 walking = FALSE;

    if (!CanFollowOnMap(map) || !TestPlayerAvatarFlags(PLAYER_AVATAR_FLAG_ON_FOOT)
     || ArePlayerFieldControlsLocked() || gPlayerAvatar.preventStep || gPaletteFade.active
     || gPlayerAvatar.objectEventId >= OBJECT_EVENTS_COUNT || gPlayerAvatar.spriteId >= MAX_SPRITES
     || VarGet(VAR_ROUTE101_STATE) < 3 || !HasJoyInParty())
    {
        if (joy != NULL)
            DestroySpriteAndFreeResources(joy);
        return;
    }

    playerEvent = &gObjectEvents[gPlayerAvatar.objectEventId];
    avatar = &gSprites[gPlayerAvatar.spriteId];
    if (!playerEvent->active || !avatar->inUse || avatar->invisible || avatar->y2 != 0)
    {
        if (joy != NULL)
            DestroySpriteAndFreeResources(joy);
        return;
    }

    // The map origin and avatar sprite use the same camera-relative pixel coordinates.
    sub_80603CC(0, 0, &origin.x, &origin.y);
    player.x = avatar->x - origin.x - 8;
    player.y = avatar->y - origin.y - 16 - avatar->centerToCornerVecY;
    facing = GetPlayerFacingDirection();
    if (facing < DIR_SOUTH || facing > DIR_EAST)
        facing = DIR_SOUTH;

    dx = player.x - sJoyTrail[sJoyTrailHead].x;
    dy = player.y - sJoyTrail[sJoyTrailHead].y;
    if (joy != NULL && (sJoyMap != map || (dx != 0 && dy != 0) || dx < -4 || dx > 4 || dy < -4 || dy > 4))
    {
        DestroySpriteAndFreeResources(joy);
        joy = NULL;
    }

    if (joy == NULL)
    {
        u8 paletteSlot;

        if (!SeedJoyTrail(player, facing, playerEvent->previousElevation))
            return;
        paletteSlot = LoadSpritePalette(&sJoyPalette);
        if (paletteSlot == 0xFF)
            return;
        sJoySpriteId = CreateSpriteAtEnd(&sJoyTemplate, 0, 0, 0);
        if (sJoySpriteId == MAX_SPRITES)
        {
            FreeSpritePaletteByTag(JOY_FOLLOW_PALETTE_TAG);
            return;
        }
        UpdateSpritePaletteWithWeather(paletteSlot);
        joy = &gSprites[sJoySpriteId];
        joy->coordOffsetEnabled = TRUE;
        sJoyMap = map;
    }
    else if (dx != 0 || dy != 0)
    {
        s16 stepX = (dx > 0) - (dx < 0);
        s16 stepY = (dy > 0) - (dy < 0);
        struct Coords16 sample = sJoyTrail[sJoyTrailHead];

        oldJoy = sJoyTrail[(sJoyTrailHead + 1) % ARRAY_COUNT(sJoyTrail)];
        do
        {
            sample.x += stepX;
            sample.y += stepY;
            sJoyTrailHead = (sJoyTrailHead + 1) % ARRAY_COUNT(sJoyTrail);
            sJoyTrail[sJoyTrailHead] = sample;
        } while (sample.x != player.x || sample.y != player.y);

        position = sJoyTrail[(sJoyTrailHead + 1) % ARRAY_COUNT(sJoyTrail)];
        if (position.x != oldJoy.x)
            facing = position.x > oldJoy.x ? DIR_EAST : DIR_WEST;
        else if (position.y != oldJoy.y)
            facing = position.y > oldJoy.y ? DIR_SOUTH : DIR_NORTH;
        walking = position.x != oldJoy.x || position.y != oldJoy.y;
    }

    position = sJoyTrail[(sJoyTrailHead + 1) % ARRAY_COUNT(sJoyTrail)];
    joy->x = origin.x + position.x + 8;
    joy->y = origin.y + position.y + 8;
    joy->oam.priority = avatar->oam.priority;
    SetObjectSubpriorityByZCoord(playerEvent->previousElevation, joy, 2);
    anim = facing - DIR_SOUTH + (walking ? 4 : 0);
    StartSpriteAnimIfDifferent(joy, anim);
}
