/*
    River Boat - a 2D top-down open-world river game
    Single file, no external assets. Requires raylib.h and raymath.h.

    Controls:
        W / Up      : throttle
        S / Down    : brake / reverse
        A / Left    : steer left
        D / Right   : steer right
        Touch       : LEFT / RIGHT (bottom-left), REV / GAS (bottom-right)
                      Multi-touch is supported, so you can steer and
                      accelerate at the same time on Android.

    Desktop build (Linux, raylib installed):
        g++ -std=c++17 main.cpp -o river_boat -lraylib -lGL -lm -lpthread -ldl -lrt -lX11

    Desktop build (Windows / MinGW, adjust include/lib paths):
        g++ -std=c++17 main.cpp -o river_boat.exe -Iraylib/include -Lraylib/lib -lraylib -lopengl32 -lgdi32 -lwinmm

    Android:
        Use the official raylib Android template (or raymob) and add this
        file to the native sources in CMakeLists.txt. No assets are needed,
        and the same main() runs unchanged.
*/

#include "raylib.h"
#include "raymath.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace {

// ---------------------------------------------------------------------------
// World constants
// ---------------------------------------------------------------------------
constexpr int WORLD_W = 4000;
constexpr int WORLD_H = 4000;
constexpr int TILE = 40;
constexpr int GRID_W = WORLD_W / TILE;   // 100
constexpr int GRID_H = WORLD_H / TILE;   // 100
constexpr float PI_F = 3.141592653589793f;
constexpr int CRATE_COUNT = 40;

const Color WATER_DEEP  = { 24, 96, 145, 255 };
const Color WATER_MID   = { 31, 115, 165, 255 };
const Color WATER_LIGHT = { 42, 132, 182, 255 };
const Color GRASS       = { 76, 142, 74, 255 };
const Color GRASS_DARK  = { 61, 122, 62, 255 };
const Color GRASS_LIGHT = { 92, 158, 82, 255 };
const Color SAND        = { 216, 194, 140, 255 };
const Color TREE_DARK   = { 34, 92, 45, 255 };
const Color TREE_LIGHT  = { 50, 124, 58, 255 };
const Color DOCK_DARK   = { 105, 72, 42, 255 };
const Color DOCK_LIGHT  = { 145, 102, 62, 255 };
const Color CRATE_COLOR = { 176, 124, 62, 255 };
const Color HULL_COLOR  = { 186, 62, 46, 255 };
const Color DECK_COLOR  = { 238, 226, 198, 255 };

// ---------------------------------------------------------------------------
// Types and state
// ---------------------------------------------------------------------------
struct Boat {
    Vector2 pos = { 2000.0f, 3400.0f };
    Vector2 vel = { 0.0f, 0.0f };
    float angle = -PI_F * 0.5f;      // radians, -PI/2 = facing north
    float angularVel = 0.0f;         // rad/s, gives steering inertia
};

struct Particle {
    Vector2 pos;
    Vector2 vel;
    float life;
    float maxLife;
    float size;
};

struct Crate {
    Vector2 pos;
    float phase;                     // bobbing animation offset
};

struct Dock {
    Vector2 pos;
    float angleDeg;                  // direction the dock extends (into water)
};

struct TouchButton {
    Rectangle rect;
    const char* label;
    const char* symbol;
    bool pressed;
};

enum ButtonId { BTN_LEFT = 0, BTN_RIGHT, BTN_REV, BTN_GAS };

bool gWater[GRID_H][GRID_W] = {};
bool gSand[GRID_H][GRID_W] = {};

Boat gBoat;
Camera2D gCamera = {};
RenderTexture2D gMinimap = {};
std::vector<Particle> gParticles;
std::vector<Crate> gCrates;
std::vector<Dock> gDocks;

TouchButton gButtons[4] = {
    { { 0, 0, 0, 0 }, "LEFT",  "<", false },
    { { 0, 0, 0, 0 }, "RIGHT", ">", false },
    { { 0, 0, 0, 0 }, "REV",   "v", false },
    { { 0, 0, 0, 0 }, "GAS",   "^", false },
};

int gScore = 0;
int gCollected = 0;
float gTime = 0.0f;
float gWakeAccumulator = 0.0f;
float gMessageTimer = 0.0f;

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------
float RiverCenterX(float y)
{
    return 2000.0f + sinf(y * 0.0012f) * 750.0f + sinf(y * 0.0030f) * 200.0f;
}

bool IsWaterTile(int gx, int gy)
{
    if (gx < 0 || gx >= GRID_W || gy < 0 || gy >= GRID_H) return false;
    return gWater[gy][gx];
}

unsigned int TileHash(int gx, int gy)
{
    unsigned int h = (unsigned int)gx * 374761393u + (unsigned int)gy * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

// DrawTriangle in raylib expects counter-clockwise vertices (in raylib's
// y-down space that means a negative cross product), so enforce the order.
void DrawTri(Vector2 a, Vector2 b, Vector2 c, Color color)
{
    float cross = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (cross > 0.0f) std::swap(b, c);
    DrawTriangle(a, b, c, color);
}

Vector2 LocalPoint(Vector2 center, Vector2 forward, Vector2 right, float lx, float ly)
{
    return { center.x + forward.x * lx + right.x * ly,
             center.y + forward.y * lx + right.y * ly };
}

// ---------------------------------------------------------------------------
// World generation
// ---------------------------------------------------------------------------
void SetCircleTiles(Vector2 center, float radius, bool water)
{
    int minGx = std::max(0, (int)floorf((center.x - radius) / TILE));
    int maxGx = std::min(GRID_W - 1, (int)floorf((center.x + radius) / TILE));
    int minGy = std::max(0, (int)floorf((center.y - radius) / TILE));
    int maxGy = std::min(GRID_H - 1, (int)floorf((center.y + radius) / TILE));

    for (int gy = minGy; gy <= maxGy; gy++) {
        for (int gx = minGx; gx <= maxGx; gx++) {
            Vector2 tileCenter = { gx * TILE + TILE * 0.5f, gy * TILE + TILE * 0.5f };
            if (Vector2Distance(tileCenter, center) <= radius)
                gWater[gy][gx] = water;
        }
    }
}

// A side creek branching off the main river. dir: -1 = west, +1 = east.
// verticalDrift bends the creek north (negative) or south (positive).
void AddCreek(float startY, int dir, float length, float width, float verticalDrift)
{
    Vector2 p = { RiverCenterX(startY), startY };
    for (float dist = 0.0f; dist < length; dist += 16.0f) {
        float taper = 1.0f - (dist / length) * 0.45f;
        SetCircleTiles(p, width * 0.5f * taper, true);
        p.x += dir * 16.0f;
        p.y += sinf(dist * 0.004f + startY * 0.01f) * 9.0f + verticalDrift;
        if (p.x < 80.0f || p.x > WORLD_W - 80.0f ||
            p.y < 80.0f || p.y > WORLD_H - 80.0f) break;
    }
}

void SpawnCrates(int count)
{
    gCrates.clear();
    int attempts = 0;
    while ((int)gCrates.size() < count && attempts < 20000) {
        attempts++;
        int gx = GetRandomValue(2, GRID_W - 3);
        int gy = GetRandomValue(2, GRID_H - 3);
        // Keep crates in open water, away from the banks.
        if (!IsWaterTile(gx, gy) || !IsWaterTile(gx - 1, gy) ||
            !IsWaterTile(gx + 1, gy) || !IsWaterTile(gx, gy - 1) ||
            !IsWaterTile(gx, gy + 1)) continue;

        Vector2 pos = { gx * TILE + TILE * 0.5f + (float)GetRandomValue(-10, 10),
                        gy * TILE + TILE * 0.5f + (float)GetRandomValue(-10, 10) };
        if (Vector2Distance(pos, gBoat.pos) < 280.0f) continue;

        bool tooClose = false;
        for (const Crate& c : gCrates) {
            if (Vector2Distance(pos, c.pos) < 170.0f) { tooClose = true; break; }
        }
        if (tooClose) continue;

        gCrates.push_back({ pos, GetRandomValue(0, 628) / 100.0f });
    }
}

void GenerateWorld()
{
    for (int gy = 0; gy < GRID_H; gy++)
        for (int gx = 0; gx < GRID_W; gx++)
            gWater[gy][gx] = false;

    // Wide winding main river, north to south.
    for (float y = 0.0f; y <= (float)WORLD_H; y += 12.0f) {
        float radius = 255.0f + sinf(y * 0.002f) * 55.0f;
        SetCircleTiles({ RiverCenterX(y), y }, radius, true);
    }

    // Two wider lake-like basins.
    SetCircleTiles({ RiverCenterX(950.0f), 950.0f }, 360.0f, true);
    SetCircleTiles({ RiverCenterX(2550.0f), 2550.0f }, 360.0f, true);

    // Side creeks.
    AddCreek(650.0f,  -1, 1400.0f, 180.0f, -4.0f);
    AddCreek(1100.0f,  1, 1500.0f, 200.0f,  5.0f);
    AddCreek(1750.0f, -1, 1600.0f, 170.0f,  6.0f);
    AddCreek(2300.0f,  1, 1400.0f, 190.0f, -5.0f);
    AddCreek(2950.0f, -1, 1300.0f, 160.0f, -3.0f);
    AddCreek(3350.0f,  1, 1200.0f, 170.0f,  4.0f);

    // Islands inside the river (narrow enough to always leave a channel).
    for (int i = 0; i < 14; i++) {
        float y = 280.0f + i * 260.0f + (float)GetRandomValue(-70, 70);
        float x = RiverCenterX(y) + (float)GetRandomValue(-125, 125);
        float radius = (float)GetRandomValue(48, 88);
        SetCircleTiles({ x, y }, radius, false);
    }

    // Boat spawn, with guaranteed open water around it.
    gBoat.pos = { RiverCenterX(3400.0f), 3400.0f };
    gBoat.vel = { 0.0f, 0.0f };
    gBoat.angle = -PI_F * 0.5f;
    gBoat.angularVel = 0.0f;
    SetCircleTiles(gBoat.pos, 150.0f, true);

    // Solid border so the boat can never leave the 4000x4000 world.
    for (int gx = 0; gx < GRID_W; gx++) {
        gWater[0][gx] = false;
        gWater[GRID_H - 1][gx] = false;
    }
    for (int gy = 0; gy < GRID_H; gy++) {
        gWater[gy][0] = false;
        gWater[gy][GRID_W - 1] = false;
    }

    // Sandy banks: land tiles touching water.
    for (int gy = 0; gy < GRID_H; gy++) {
        for (int gx = 0; gx < GRID_W; gx++) {
            gSand[gy][gx] = !gWater[gy][gx] &&
                (IsWaterTile(gx - 1, gy) || IsWaterTile(gx + 1, gy) ||
                 IsWaterTile(gx, gy - 1) || IsWaterTile(gx, gy + 1));
        }
    }

    // Wooden docks on random banks, spread apart.
    gDocks.clear();
    int attempts = 0;
    while ((int)gDocks.size() < 12 && attempts < 8000) {
        attempts++;
        int gx = GetRandomValue(2, GRID_W - 3);
        int gy = GetRandomValue(2, GRID_H - 3);
        if (!IsWaterTile(gx, gy)) continue;

        float angleDeg;
        if (!IsWaterTile(gx - 1, gy))      angleDeg = 0.0f;    // land west
        else if (!IsWaterTile(gx + 1, gy)) angleDeg = 180.0f;  // land east
        else if (!IsWaterTile(gx, gy - 1)) angleDeg = 90.0f;   // land north
        else if (!IsWaterTile(gx, gy + 1)) angleDeg = -90.0f;  // land south
        else continue;

        float rad = angleDeg * DEG2RAD;
        Vector2 pos = { gx * TILE + TILE * 0.5f + cosf(rad) * 18.0f,
                        gy * TILE + TILE * 0.5f + sinf(rad) * 18.0f };

        bool tooClose = false;
        for (const Dock& d : gDocks) {
            if (Vector2Distance(pos, d.pos) < 420.0f) { tooClose = true; break; }
        }
        if (!tooClose) gDocks.push_back({ pos, angleDeg });
    }

    SpawnCrates(CRATE_COUNT);
}

// Pre-render the whole map once; the mini-map then costs one texture draw.
void CreateMinimapTexture()
{
    const int TEX = 400;                       // 4 px per tile
    const int px = TEX / GRID_W;
    gMinimap = LoadRenderTexture(TEX, TEX);
    BeginTextureMode(gMinimap);
    ClearBackground(GRASS_DARK);
    for (int gy = 0; gy < GRID_H; gy++) {
        for (int gx = 0; gx < GRID_W; gx++) {
            if (gWater[gy][gx])
                DrawRectangle(gx * px, gy * px, px, px, WATER_MID);
            else if (gSand[gy][gx])
                DrawRectangle(gx * px, gy * px, px, px, SAND);
        }
    }
    EndTextureMode();
}

// ---------------------------------------------------------------------------
// Collision: two circles (bow + stern) pushed out of land tiles.
// The velocity component into the bank is removed, so the boat slides
// along the shore instead of sticking to it.
// ---------------------------------------------------------------------------
void ResolveCircle(Vector2 center, float radius)
{
    int minGx = std::max(0, (int)floorf((center.x - radius) / TILE));
    int maxGx = std::min(GRID_W - 1, (int)floorf((center.x + radius) / TILE));
    int minGy = std::max(0, (int)floorf((center.y - radius) / TILE));
    int maxGy = std::min(GRID_H - 1, (int)floorf((center.y + radius) / TILE));

    for (int gy = minGy; gy <= maxGy; gy++) {
        for (int gx = minGx; gx <= maxGx; gx++) {
            if (gWater[gy][gx]) continue;

            float rectX = gx * (float)TILE;
            float rectY = gy * (float)TILE;
            Vector2 closest = { std::clamp(center.x, rectX, rectX + TILE),
                                std::clamp(center.y, rectY, rectY + TILE) };
            Vector2 delta = Vector2Subtract(center, closest);
            float distSq = delta.x * delta.x + delta.y * delta.y;
            if (distSq >= radius * radius) continue;

            Vector2 normal;
            float penetration;
            if (distSq > 0.0001f) {
                float dist = sqrtf(distSq);
                normal = { delta.x / dist, delta.y / dist };
                penetration = radius - dist;
            } else {
                // Center is inside the land tile: exit through the nearest edge.
                float left = center.x - rectX;
                float right = rectX + TILE - center.x;
                float top = center.y - rectY;
                float bottom = rectY + TILE - center.y;
                float m = std::min(std::min(left, right), std::min(top, bottom));
                if (m == left)        { normal = { -1, 0 }; penetration = left + radius; }
                else if (m == right)  { normal = { 1, 0 };  penetration = right + radius; }
                else if (m == top)    { normal = { 0, -1 }; penetration = top + radius; }
                else                  { normal = { 0, 1 };  penetration = bottom + radius; }
            }

            gBoat.pos = Vector2Add(gBoat.pos, Vector2Scale(normal, penetration));
            center = Vector2Add(center, Vector2Scale(normal, penetration));

            float vn = Vector2DotProduct(gBoat.vel, normal);
            if (vn < 0.0f) {
                gBoat.vel = Vector2Subtract(gBoat.vel, Vector2Scale(normal, vn * 1.12f));
                gBoat.angularVel *= 0.85f;
            }
        }
    }
}

void ResolveCollisions()
{
    Vector2 forward = { cosf(gBoat.angle), sinf(gBoat.angle) };
    for (int i = 0; i < 3; i++) {
        ResolveCircle(Vector2Add(gBoat.pos, Vector2Scale(forward, 18.0f)), 14.0f);
        ResolveCircle(Vector2Subtract(gBoat.pos, Vector2Scale(forward, 14.0f)), 14.0f);
    }
}

// ---------------------------------------------------------------------------
// Boat physics + wake
// ---------------------------------------------------------------------------
void UpdateBoat(float throttle, float steer, float dt)
{
    Vector2 forward = { cosf(gBoat.angle), sinf(gBoat.angle) };
    float forwardSpeed = Vector2DotProduct(gBoat.vel, forward);

    // Steering with inertia. Turning is weak at a standstill, strong at
    // speed, and reversed while backing up, like a real rudder.
    float speedFactor = std::clamp(fabsf(forwardSpeed) / 160.0f, 0.0f, 1.0f);
    float steerDir = (forwardSpeed < -15.0f) ? -1.0f : 1.0f;
    float targetAngularVel = steer * steerDir * (0.55f + 1.45f * speedFactor);
    float blend = 1.0f - expf(-(steer != 0.0f ? 3.5f : 5.0f) * dt);
    gBoat.angularVel += (targetAngularVel - gBoat.angularVel) * blend;
    gBoat.angle += gBoat.angularVel * dt;

    // Re-decompose velocity against the new heading. The sideways part is
    // damped gradually rather than killed, which is what creates drift.
    forward = { cosf(gBoat.angle), sinf(gBoat.angle) };
    Vector2 right = { -forward.y, forward.x };
    forwardSpeed = Vector2DotProduct(gBoat.vel, forward);
    float lateralSpeed = Vector2DotProduct(gBoat.vel, right);

    if (throttle > 0.0f)      forwardSpeed += 235.0f * dt;
    else if (throttle < 0.0f) forwardSpeed -= (forwardSpeed > 20.0f ? 330.0f : 155.0f) * dt;

    float drag = (throttle == 0.0f) ? 0.77f : 0.32f;   // water drag
    forwardSpeed *= expf(-drag * dt);
    lateralSpeed *= expf(-2.2f * dt);                    // hull grip
    forwardSpeed = std::clamp(forwardSpeed, -130.0f, 350.0f);

    gBoat.vel = Vector2Add(Vector2Scale(forward, forwardSpeed),
                           Vector2Scale(right, lateralSpeed));
    gBoat.pos = Vector2Add(gBoat.pos, Vector2Scale(gBoat.vel, dt));
    ResolveCollisions();

    // Foam wake trailing from the stern.
    float speed = Vector2Length(gBoat.vel);
    if (speed > 35.0f) {
        gWakeAccumulator += dt * (speed / 350.0f) * 90.0f;
        while (gWakeAccumulator >= 1.0f) {
            gWakeAccumulator -= 1.0f;
            if ((int)gParticles.size() >= 900) break;
            Vector2 stern = Vector2Subtract(gBoat.pos, Vector2Scale(forward, 24.0f));
            stern = Vector2Add(stern, Vector2Scale(right, (float)GetRandomValue(-8, 8)));
            Vector2 vel = Vector2Add(Vector2Scale(gBoat.vel, 0.25f),
                                     Vector2Scale(forward, -20.0f));
            vel = Vector2Add(vel, Vector2Scale(right, (float)GetRandomValue(-12, 12)));
            float life = GetRandomValue(90, 160) / 100.0f;
            gParticles.push_back({ stern, vel, life, life,
                                   (float)GetRandomValue(4, 9) });
        }
    }
}

void UpdateParticles(float dt)
{
    for (Particle& p : gParticles) {
        p.life -= dt;
        p.pos = Vector2Add(p.pos, Vector2Scale(p.vel, dt));
        p.vel = Vector2Scale(p.vel, expf(-1.5f * dt));
    }
    gParticles.erase(
        std::remove_if(gParticles.begin(), gParticles.end(),
                       [](const Particle& p) { return p.life <= 0.0f; }),
        gParticles.end());
}

void Splash(Vector2 pos)
{
    for (int i = 0; i < 16 && (int)gParticles.size() < 900; i++) {
        float a = GetRandomValue(0, 628) / 100.0f;
        float s = (float)GetRandomValue(30, 110);
        float life = GetRandomValue(40, 80) / 100.0f;
        gParticles.push_back({ pos, { cosf(a) * s, sinf(a) * s }, life, life,
                               (float)GetRandomValue(3, 7) });
    }
}

// ---------------------------------------------------------------------------
// Drawing the world (only tiles inside the camera view)
// ---------------------------------------------------------------------------
void DrawWorld()
{
    float halfW = GetScreenWidth() * 0.5f / gCamera.zoom + 80.0f;
    float halfH = GetScreenHeight() * 0.5f / gCamera.zoom + 80.0f;
    int minGx = std::clamp((int)((gCamera.target.x - halfW) / TILE), 0, GRID_W - 1);
    int maxGx = std::clamp((int)((gCamera.target.x + halfW) / TILE), 0, GRID_W - 1);
    int minGy = std::clamp((int)((gCamera.target.y - halfH) / TILE), 0, GRID_H - 1);
    int maxGy = std::clamp((int)((gCamera.target.y + halfH) / TILE), 0, GRID_H - 1);

    for (int gy = minGy; gy <= maxGy; gy++) {
        for (int gx = minGx; gx <= maxGx; gx++) {
            unsigned int h = TileHash(gx, gy);
            Color color;
            if (gWater[gy][gx]) {
                color = (h % 3 == 0) ? WATER_DEEP :
                        (h % 3 == 1) ? WATER_MID : WATER_LIGHT;
            } else if (gSand[gy][gx]) {
                color = SAND;
            } else {
                color = (h % 3 == 0) ? GRASS_DARK :
                        (h % 3 == 1) ? GRASS : GRASS_LIGHT;
            }
            DrawRectangle(gx * TILE, gy * TILE, TILE + 1, TILE + 1, color);

            Vector2 center = { gx * TILE + TILE * 0.5f, gy * TILE + TILE * 0.5f };
            if (!gWater[gy][gx] && !gSand[gy][gx] && h % 6 == 0) {
                // Tree.
                Vector2 tree = { center.x + (float)((h >> 8) % 17) - 8.0f,
                                 center.y + (float)((h >> 16) % 17) - 8.0f };
                DrawCircleV(tree, 13.0f, TREE_DARK);
                DrawCircleV({ tree.x - 4.0f, tree.y - 4.0f }, 9.0f, TREE_LIGHT);
            } else if (gSand[gy][gx] && h % 13 == 0) {
                DrawCircleV(center, 5.0f, Color{ 150, 150, 145, 255 });
            }
        }
    }

    // Docks.
    for (const Dock& dock : gDocks) {
        float rad = dock.angleDeg * DEG2RAD;
        Vector2 f = { cosf(rad), sinf(rad) };
        Vector2 r = { -f.y, f.x };
DrawRectanglePro({ dock.pos.x, dock.pos.y, 82.0f, 26.0f },
                         { 41.0f, 13.0f }, dock.angleDeg, DOCK_DARK);
        DrawRectanglePro({ dock.pos.x, dock.pos.y, 76.0f, 20.0f },
                         { 38.0f, 10.0f }, dock.angleDeg, DOCK_LIGHT);
        for (int i = -3; i <= 3; i++) {
            Vector2 a = LocalPoint(dock.pos, f, r, i * 11.0f, -12.0f);
            Vector2 b = LocalPoint(dock.pos, f, r, i * 11.0f, 12.0f);
            DrawLineEx(a, b, 2.0f, DOCK_DARK);
        }
        DrawCircleV(LocalPoint(dock.pos, f, r, 36.0f, -10.0f), 4.0f, DOCK_DARK);
        DrawCircleV(LocalPoint(dock.pos, f, r, 36.0f, 10.0f), 4.0f, DOCK_DARK);
    }

    // Floating cargo crates.
    for (const Crate& crate : gCrates) {
        float bob = sinf(gTime * 2.0f + crate.phase) * 3.0f;
        float rotDeg = sinf(gTime * 1.3f + crate.phase) * 9.0f;
        Vector2 pos = { crate.pos.x, crate.pos.y + bob };
        DrawCircleV({ crate.pos.x + 4.0f, crate.pos.y + 7.0f }, 16.0f,
                    Fade(BLACK, 0.18f));
        DrawRectanglePro({ pos.x, pos.y, 30.0f, 30.0f }, { 15.0f, 15.0f },
                         rotDeg, CRATE_COLOR);

        float rad = rotDeg * DEG2RAD;
        Vector2 f = { cosf(rad), sinf(rad) };
        Vector2 r = { -f.y, f.x };
        Vector2 c1 = LocalPoint(pos, f, r, -15.0f, -15.0f);
        Vector2 c2 = LocalPoint(pos, f, r, 15.0f, -15.0f);
        Vector2 c3 = LocalPoint(pos, f, r, 15.0f, 15.0f);
        Vector2 c4 = LocalPoint(pos, f, r, -15.0f, 15.0f);
        DrawLineEx(c1, c2, 3.0f, DOCK_DARK);
        DrawLineEx(c2, c3, 3.0f, DOCK_DARK);
        DrawLineEx(c3, c4, 3.0f, DOCK_DARK);
        DrawLineEx(c4, c1, 3.0f, DOCK_DARK);
        DrawLineEx(c1, c3, 2.0f, DOCK_DARK);
        DrawLineEx(c2, c4, 2.0f, DOCK_DARK);
    }

    // Wake foam.
    for (const Particle& p : gParticles) {
        float t = p.life / p.maxLife;
        DrawCircleV(p.pos, p.size * (1.0f + (1.0f - t) * 1.6f),
                    Fade(WHITE, t * 0.55f));
    }

    // Boat.
    Vector2 forward = { cosf(gBoat.angle), sinf(gBoat.angle) };
    Vector2 right = { -forward.y, forward.x };
    float angleDeg = gBoat.angle * RAD2DEG;

    DrawRectanglePro({ gBoat.pos.x + 5.0f, gBoat.pos.y + 7.0f, 56.0f, 32.0f },
                     { 28.0f, 16.0f }, angleDeg, Fade(BLACK, 0.20f));
    DrawRectanglePro({ gBoat.pos.x, gBoat.pos.y, 52.0f, 30.0f },
                     { 26.0f, 15.0f }, angleDeg, HULL_COLOR);
    DrawTri(LocalPoint(gBoat.pos, forward, right, 38.0f, 0.0f),
            LocalPoint(gBoat.pos, forward, right, 16.0f, 15.0f),
            LocalPoint(gBoat.pos, forward, right, 16.0f, -15.0f),
            HULL_COLOR);

    Vector2 deck = LocalPoint(gBoat.pos, forward, right, -3.0f, 0.0f);
    DrawRectanglePro({ deck.x, deck.y, 36.0f, 20.0f }, { 18.0f, 10.0f },
                     angleDeg, DECK_COLOR);

    Vector2 cabin = LocalPoint(gBoat.pos, forward, right, 2.0f, 0.0f);
    DrawRectanglePro({ cabin.x, cabin.y, 17.0f, 15.0f }, { 8.5f, 7.5f },
                     angleDeg, WHITE);
    Vector2 windowPos = LocalPoint(gBoat.pos, forward, right, 7.0f, 0.0f);
    DrawRectanglePro({ windowPos.x, windowPos.y, 6.0f, 12.0f }, { 3.0f, 6.0f },
                     angleDeg, Color{ 70, 140, 190, 255 });

    Vector2 cargo = LocalPoint(gBoat.pos, forward, right, -17.0f, 0.0f);
    DrawRectanglePro({ cargo.x, cargo.y, 13.0f, 13.0f }, { 6.5f, 6.5f },
                     angleDeg, CRATE_COLOR);
    DrawLineEx(LocalPoint(gBoat.pos, forward, right, -24.0f, 0.0f),
               LocalPoint(gBoat.pos, forward, right, 34.0f, 0.0f),
               3.0f, Fade(WHITE, 0.35f));
}

// ---------------------------------------------------------------------------
// HUD + mini-map
// ---------------------------------------------------------------------------
void DrawMinimap(int screenW, int screenH)
{
    float mapSize = std::clamp(std::min(screenW, screenH) * 0.30f, 132.0f, 224.0f);
    Rectangle dest = { screenW - mapSize - 16.0f, 16.0f, mapSize, mapSize };

    DrawRectangleRec({ dest.x - 3.0f, dest.y - 3.0f, mapSize + 6.0f, mapSize + 6.0f },
                     Fade(BLACK, 0.55f));
    // Negative source height flips the render texture upright.
    DrawTexturePro(gMinimap.texture,
                   { 0.0f, 0.0f, (float)gMinimap.texture.width,
                     -(float)gMinimap.texture.height },
                   dest, { 0.0f, 0.0f }, 0.0f, WHITE);

    auto toMap = [&](Vector2 world) {
        return Vector2{ dest.x + world.x / WORLD_W * mapSize,
                        dest.y + world.y / WORLD_H * mapSize };
    };

    // Camera view rectangle.
    Vector2 viewCenter = toMap(gCamera.target);
    float viewW = screenW / gCamera.zoom / WORLD_W * mapSize;
    float viewH = screenH / gCamera.zoom / WORLD_H * mapSize;
    DrawRectangleLinesEx({ viewCenter.x - viewW * 0.5f, viewCenter.y - viewH * 0.5f,
                           viewW, viewH },
                         1.0f, Fade(WHITE, 0.45f));

    for (const Dock& dock : gDocks)
        DrawCircleV(toMap(dock.pos), 3.0f, Color{ 255, 170, 70, 255 });
    for (const Crate& crate : gCrates)
        DrawCircleV(toMap(crate.pos), 2.5f, YELLOW);

    // Player as a rotating triangle.
    Vector2 center = toMap(gBoat.pos);
    Vector2 f = { cosf(gBoat.angle), sinf(gBoat.angle) };
    Vector2 r = { -f.y, f.x };
    Vector2 tip = LocalPoint(center, f, r, 10.0f, 0.0f);
    Vector2 baseL = LocalPoint(center, f, r, -7.0f, -5.5f);
    Vector2 baseR = LocalPoint(center, f, r, -7.0f, 5.5f);
    DrawTri(tip, baseL, baseR, WHITE);
    DrawLineEx(tip, baseL, 1.5f, BLACK);
    DrawLineEx(tip, baseR, 1.5f, BLACK);
    DrawLineEx(baseL, baseR, 1.5f, BLACK);

    DrawRectangleLinesEx(dest, 2.0f, Fade(WHITE, 0.8f));
    DrawText("MAP", (int)dest.x + 6, (int)dest.y + 4, 14, WHITE);
}

void DrawHUD(int screenW, int screenH)
{
    Vector2 forward = { cosf(gBoat.angle), sinf(gBoat.angle) };
    float knots = fabsf(Vector2DotProduct(gBoat.vel, forward)) / 18.0f;

    DrawRectangleRec({ 16.0f, 16.0f, 218.0f, 88.0f }, Fade(BLACK, 0.45f));
    DrawRectangleLinesEx({ 16.0f, 16.0f, 218.0f, 88.0f }, 2.0f, Fade(WHITE, 0.5f));
    DrawText(TextFormat("SCORE  %d", gScore), 30, 26, 22, WHITE);
    DrawText(TextFormat("CRATES %d  (%d left)", gCollected, (int)gCrates.size()),
             30, 52, 18, Color{ 255, 220, 130, 255 });
    DrawText(TextFormat("SPEED  %.1f kn", knots), 30, 76, 18,
             Color{ 170, 225, 255, 255 });

    DrawMinimap(screenW, screenH);

    if (gMessageTimer > 0.0f) {
        const char* msg = "River cleared! +100 - new crates spawned";
        int fontSize = (screenW < 700) ? 17 : 24;
        int w = MeasureText(msg, fontSize);
        DrawRectangleRec({ screenW * 0.5f - w * 0.5f - 14.0f, 112.0f,
                           (float)w + 28.0f, 40.0f }, Fade(BLACK, 0.55f));
        DrawText(msg, screenW / 2 - w / 2, 112 + (40 - fontSize) / 2,
                 fontSize, YELLOW);
    }

    if (screenW > 820) {
        const char* hint = "WASD / Arrow keys to sail - collect the crates";
        int w = MeasureText(hint, 18);
        DrawText(hint, screenW / 2 - w / 2, screenH - 30, 18, Fade(WHITE, 0.75f));
    }
}

// ---------------------------------------------------------------------------
// Touch + mouse buttons
// ---------------------------------------------------------------------------
void UpdateTouchButtons(int screenW, int screenH)
{
    float size = std::clamp(std::min(screenW, screenH) * 0.17f, 72.0f, 112.0f);
    float margin = 18.0f;
    float gap = 14.0f;
    float y = screenH - margin - size;

    gButtons[BTN_LEFT].rect  = { margin, y, size, size };
    gButtons[BTN_RIGHT].rect = { margin + size + gap, y, size, size };
    gButtons[BTN_REV].rect   = { screenW - margin - size * 2.0f - gap, y, size, size };
    gButtons[BTN_GAS].rect   = { screenW - margin - size, y, size, size };

    for (TouchButton& b : gButtons) b.pressed = false;

    // Real multi-touch: every finger is tested against every button, so
    // steering with one thumb and throttling with the other works.
    int touchCount = GetTouchPointCount();
    for (int i = 0; i < touchCount; i++) {
        Vector2 touch = GetTouchPosition(i);
        for (TouchButton& b : gButtons) {
            if (CheckCollisionPointRec(touch, b.rect)) b.pressed = true;
        }
    }

    // Mouse fallback, handy for testing the touch layout on desktop.
    if (IsMouseButtonDown(MOUSE_LEFT_BUTTON)) {
        Vector2 mouse = GetMousePosition();
        for (TouchButton& b : gButtons) {
            if (CheckCollisionPointRec(mouse, b.rect)) b.pressed = true;
        }
    }
}

void DrawTouchButtons()
{
    const Color colors[4] = {
        { 60, 110, 170, 255 },   // LEFT
        { 60, 110, 170, 255 },   // RIGHT
        { 190, 80, 55, 255 },    // REV
        { 55, 160, 85, 255 },    // GAS
    };

    for (int i = 0; i < 4; i++) {
        const TouchButton& b = gButtons[i];
        DrawRectangleRec(b.rect, Fade(colors[i], b.pressed ? 0.72f : 0.38f));
        DrawRectangleLinesEx(b.rect, 2.0f, Fade(WHITE, b.pressed ? 0.95f : 0.55f));

        int symbolW = MeasureText(b.symbol, 30);
        DrawText(b.symbol,
                 (int)(b.rect.x + b.rect.width * 0.5f) - symbolW / 2,
                 (int)(b.rect.y + b.rect.height * 0.16f), 30, WHITE);

        int labelW = MeasureText(b.label, 18);
        DrawText(b.label,
                 (int)(b.rect.x + b.rect.width * 0.5f) - labelW / 2,
                 (int)(b.rect.y + b.rect.height * 0.62f), 18, WHITE);
    }
}

} // namespace

int main()
{
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT);
    InitWindow(1280, 720, "River Boat");
    SetTargetFPS(60);
    SetRandomSeed(20261226);   // deterministic river, islands, docks, crates

    GenerateWorld();
    CreateMinimapTexture();

    gCamera.target = gBoat.pos;
    gCamera.offset = { GetScreenWidth() * 0.5f, GetScreenHeight() * 0.5f };
    gCamera.rotation = 0.0f;
    gCamera.zoom = 1.0f;

    while (!WindowShouldClose()) {
        float dt = std::min(GetFrameTime(), 1.0f / 30.0f);
        gTime += dt;
        if (gMessageTimer > 0.0f) gMessageTimer -= dt;

        int screenW = GetScreenWidth();
        int screenH = GetScreenHeight();

        UpdateTouchButtons(screenW, screenH);

        float throttle = 0.0f;
        float steer = 0.0f;
        if (IsKeyDown(KEY_W) || IsKeyDown(KEY_UP) || gButtons[BTN_GAS].pressed)
            throttle += 1.0f;
        if (IsKeyDown(KEY_S) || IsKeyDown(KEY_DOWN) || gButtons[BTN_REV].pressed)
            throttle -= 1.0f;
        if (IsKeyDown(KEY_D) || IsKeyDown(KEY_RIGHT) || gButtons[BTN_RIGHT].pressed)
            steer += 1.0f;
        if (IsKeyDown(KEY_A) || IsKeyDown(KEY_LEFT) || gButtons[BTN_LEFT].pressed)
            steer -= 1.0f;

        UpdateBoat(throttle, steer, dt);
        UpdateParticles(dt);

        // Collect crates.
        for (int i = (int)gCrates.size() - 1; i >= 0; i--) {
            if (Vector2Distance(gBoat.pos, gCrates[i].pos) < 42.0f) {
                Splash(gCrates[i].pos);
                gCrates.erase(gCrates.begin() + i);
                gScore += 10;
                gCollected++;
            }
        }
        if (gCrates.empty()) {
            gScore += 100;
            gMessageTimer = 3.5f;
            SpawnCrates(CRATE_COUNT);
        }

        // Smooth follow camera, kept inside the world where possible.
        gCamera.zoom = std::clamp(screenH / 760.0f, 0.65f, 1.05f);
        gCamera.offset = { screenW * 0.5f, screenH * 0.5f };
        float camBlend = 1.0f - expf(-4.5f * dt);
        gCamera.target = Vector2Lerp(gCamera.target, gBoat.pos, camBlend);

        float halfViewW = screenW * 0.5f / gCamera.zoom;
        float halfViewH = screenH * 0.5f / gCamera.zoom;
        if (halfViewW < WORLD_W * 0.5f)
            gCamera.target.x = std::clamp(gCamera.target.x, halfViewW, WORLD_W - halfViewW);
        else
            gCamera.target.x = WORLD_W * 0.5f;
        if (halfViewH < WORLD_H * 0.5f)
            gCamera.target.y = std::clamp(gCamera.target.y, halfViewH, WORLD_H - halfViewH);
        else
            gCamera.target.y = WORLD_H * 0.5f;

        BeginDrawing();
        ClearBackground(WATER_DEEP);

        BeginMode2D(gCamera);
        DrawWorld();
        EndMode2D();

        DrawHUD(screenW, screenH);
        DrawTouchButtons();

        EndDrawing();
    }

    UnloadRenderTexture(gMinimap);
    CloseWindow();
    return 0;
}

   