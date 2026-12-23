#include "WorkshopWorld.h"
#include <algorithm>
#include <cmath>
#include <cstring>

const int WorkshopWorld::kGridSize;
constexpr float WorkshopWorld::kCellSize;
constexpr float WorkshopWorld::kWorldSize;
constexpr float WorkshopWorld::kWallHeight;
constexpr float WorkshopWorld::kCamHeight;
constexpr float WorkshopWorld::kRobotRadius;

namespace
{
    inline float ClampF(float v, float lo, float hi)
    {
        if(v < lo) return lo;
        if(v > hi) return hi;
        return v;
    }

    // 射线与 2D 轴对齐矩形求交，返回最近正交距；无交点返回 maxDist
    float IntersectRayAabb(float ox, float oy, float dx, float dy,
                           float minX, float minY, float maxX, float maxY,
                           float maxDist)
    {
        float tmin = 0.0f;
        float tmax = maxDist;

        if(std::fabs(dx) < 1e-6f)
        {
            if(ox < minX || ox > maxX) return maxDist;
        }
        else
        {
            float inv = 1.0f / dx;
            float t1 = (minX - ox) * inv;
            float t2 = (maxX - ox) * inv;
            if(t1 > t2) std::swap(t1, t2);
            if(t1 > tmin) tmin = t1;
            if(t2 < tmax) tmax = t2;
            if(tmin > tmax) return maxDist;
        }

        if(std::fabs(dy) < 1e-6f)
        {
            if(oy < minY || oy > maxY) return maxDist;
        }
        else
        {
            float inv = 1.0f / dy;
            float t1 = (minY - oy) * inv;
            float t2 = (maxY - oy) * inv;
            if(t1 > t2) std::swap(t1, t2);
            if(t1 > tmin) tmin = t1;
            if(t2 < tmax) tmax = t2;
            if(tmin > tmax) return maxDist;
        }

        return (tmin >= 0.0f && tmin < maxDist) ? tmin : maxDist;
    }

    // 射线与 2D 圆求交，返回最近正交距；无交点返回 maxDist
    float IntersectRayCircle(float ox, float oy, float dx, float dy,
                             float cx, float cy, float r, float maxDist)
    {
        float fx = ox - cx;
        float fy = oy - cy;
        float b = fx * dx + fy * dy;
        float c = fx * fx + fy * fy - r * r;
        if(c <= 0.0f) return 0.0f;
        if(b > 0.0f) return maxDist;
        float disc = b * b - c;
        if(disc < 0.0f) return maxDist;
        float t = -b - std::sqrt(disc);
        return (t >= 0.0f && t < maxDist) ? t : maxDist;
    }
}

WorkshopWorld::WorkshopWorld()
{
    // 16x16 危化品车间布局（row 15 = 北, row 0 = 南; col 0 = 西, col 15 = 东）
    // 0=普通混凝土地面, 7=安全主通道, 8=防泄漏围堰区
    // 1=混凝土墙, 2=三色管廊墙, 3=仪表阀门控制墙, 4=危化警示墙, 5=防爆卷帘门, 6=黄黑承重柱
    static const uint8_t kLayoutNorthToSouth[kGridSize][kGridSize] = {
        //0  1  2  3  4  5  6  7  8  9 10 11 12 13 14 15
        { 1, 2, 2, 4, 2, 2, 1, 5, 5, 1, 2, 2, 4, 2, 2, 1 }, // y=15 北外墙（中间防爆门）
        { 2, 8, 8, 8, 8, 2, 0, 7, 7, 0, 0, 0, 0, 0, 0, 2 }, // y=14 西北：储罐区A + 隔断管廊墙 | 东北：危化桶区B
        { 2, 8, 8, 8, 8, 3, 0, 7, 7, 0, 0, 0, 0, 0, 0, 3 }, // y=13 西北隔断仪表控制墙(5,13)
        { 4, 8, 8, 8, 8, 0, 6, 7, 7, 6, 0, 0, 0, 0, 0, 2 }, // y=12 北通道承重柱(6,12)(9,12)
        { 2, 0, 0, 0, 0, 0, 0, 7, 7, 0, 0, 0, 0, 0, 0, 4 }, // y=11
        { 1, 0, 0, 6, 0, 0, 0, 7, 7, 0, 0, 0, 6, 0, 0, 2 }, // y=10 中北承重柱(3,10)(12,10)
        { 5, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 5 }, // y=9  东西主巡检大道（3m宽，西东双防爆门）
        { 5, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 5 }, // y=8  东西主巡检大道
        { 1, 0, 0, 6, 0, 0, 0, 7, 7, 0, 0, 0, 6, 0, 0, 2 }, // y=7  中南承重柱(3,7)(12,7)
        { 2, 0, 0, 0, 0, 0, 0, 7, 7, 0, 0, 0, 0, 0, 0, 3 }, // y=6
        { 4, 0, 0, 0, 0, 0, 6, 7, 7, 6, 0, 8, 8, 8, 8, 3 }, // y=5  南通道承重柱(6,5)(9,5) | 东南：反应釜区C
        { 2, 0, 0, 0, 0, 0, 0, 7, 7, 0, 0, 8, 8, 8, 8, 4 }, // y=4
        { 2, 0, 0, 0, 0, 0, 0, 7, 7, 0, 3, 8, 8, 8, 8, 3 }, // y=3  东南隔断仪表控制墙(10,3)
        { 3, 0, 0, 0, 0, 0, 0, 7, 7, 0, 2, 8, 8, 8, 8, 2 }, // y=2  东南隔断管廊墙(10,2)
        { 2, 0, 0, 0, 0, 0, 0, 7, 7, 0, 0, 0, 0, 0, 0, 2 }, // y=1
        { 1, 2, 3, 4, 2, 2, 1, 5, 5, 1, 2, 2, 3, 4, 2, 1 }  // y=0  南外墙（中间防爆门）
    };

    for(int y = 0; y < kGridSize; ++y)
    {
        for(int x = 0; x < kGridSize; ++x)
        {
            grid_[y][x] = kLayoutNorthToSouth[kGridSize - 1 - y][x];
        }
    }

    auto addProp = [this](PropType type, float x, float y, float radius, float height,
                          float baseZ, bool solid, float phase) {
        Prop p;
        p.type = type;
        p.x = x;
        p.y = y;
        p.radius = radius;
        p.height = height;
        p.base_z = baseZ;
        p.solid = solid;
        p.phase = phase;
        props_.push_back(p);
    };

    // 1. 西北储罐区 A：4 座大型不锈钢危化品立式储罐
    addProp(PROP_TANK, 3.30f, 20.40f, 0.62f, 2.95f, 0.0f, true, 0.0f);
    addProp(PROP_TANK, 5.70f, 20.40f, 0.62f, 2.95f, 0.0f, true, 0.7f);
    addProp(PROP_TANK, 3.30f, 17.60f, 0.62f, 2.95f, 0.0f, true, 1.4f);
    addProp(PROP_TANK, 7.50f, 17.00f, 0.62f, 2.95f, 0.0f, true, 2.1f); // robot01 开局左前方清晰可见

    // 2. 东南反应釜与阀门区 C：3 座高压反应釜
    addProp(PROP_REACTOR, 18.50f, 7.60f, 0.54f, 2.65f, 0.0f, true, 0.3f); // 泄漏点所在反应釜
    addProp(PROP_REACTOR, 20.80f, 7.60f, 0.54f, 2.65f, 0.0f, true, 1.1f);
    addProp(PROP_REACTOR, 19.60f, 4.60f, 0.54f, 2.65f, 0.0f, true, 1.9f);

    // 3. 200L 危化品铁桶簇（黄/蓝/红三色）
    // 主大道右前景（robot01 开局一眼可见）
    addProp(PROP_DRUM_YELLOW, 6.80f, 10.90f, 0.28f, 0.88f, 0.0f, true, 0.0f);
    addProp(PROP_DRUM_BLUE,   7.55f, 10.70f, 0.28f, 0.88f, 0.0f, true, 0.0f);
    addProp(PROP_DRUM_RED,    7.10f, 10.00f, 0.28f, 0.88f, 0.0f, true, 0.0f);
    // 主大道东段北侧（纵深视差层次）
    addProp(PROP_DRUM_RED,    14.80f, 15.10f, 0.28f, 0.88f, 0.0f, true, 0.0f);
    addProp(PROP_DRUM_YELLOW, 15.45f, 14.85f, 0.28f, 0.88f, 0.0f, true, 0.0f);
    // 东北危化桶存储区 B
    addProp(PROP_DRUM_YELLOW, 16.50f, 19.80f, 0.28f, 0.88f, 0.0f, true, 0.0f);
    addProp(PROP_DRUM_YELLOW, 17.20f, 19.60f, 0.28f, 0.88f, 0.0f, true, 0.0f);
    addProp(PROP_DRUM_RED,    16.85f, 20.45f, 0.28f, 0.88f, 0.0f, true, 0.0f);
    addProp(PROP_DRUM_BLUE,   19.80f, 18.40f, 0.28f, 0.88f, 0.0f, true, 0.0f);
    addProp(PROP_DRUM_YELLOW, 20.50f, 18.70f, 0.28f, 0.88f, 0.0f, true, 0.0f);
    addProp(PROP_DRUM_BLUE,   20.20f, 17.75f, 0.28f, 0.88f, 0.0f, true, 0.0f);
    // 西南装卸区 D
    addProp(PROP_DRUM_BLUE,   3.60f, 5.20f, 0.28f, 0.88f, 0.0f, true, 0.0f);
    addProp(PROP_DRUM_RED,    4.30f, 5.00f, 0.28f, 0.88f, 0.0f, true, 0.0f);

    // 4. 黄黑防撞护栏立柱
    addProp(PROP_BOLLARD, 5.10f, 15.65f, 0.11f, 0.92f, 0.0f, true, 0.0f);
    addProp(PROP_BOLLARD, 8.20f, 15.65f, 0.11f, 0.92f, 0.0f, true, 0.0f);
    addProp(PROP_BOLLARD, 9.70f, 15.30f, 0.11f, 0.92f, 0.0f, true, 0.0f);
    addProp(PROP_BOLLARD, 14.30f, 11.70f, 0.11f, 0.92f, 0.0f, true, 0.0f);
    addProp(PROP_BOLLARD, 15.80f, 10.60f, 0.11f, 0.92f, 0.0f, true, 0.0f);
    addProp(PROP_BOLLARD, 15.80f, 8.50f,  0.11f, 0.92f, 0.0f, true, 0.0f);

    // 5. 橙白反光警示锥桶（走廊避障与危险区隔离）
    addProp(PROP_CONE, 6.40f, 12.25f, 0.20f, 0.65f, 0.0f, true, 0.0f);
    addProp(PROP_CONE, 9.30f, 14.65f, 0.20f, 0.65f, 0.0f, true, 0.0f);
    addProp(PROP_CONE, 14.20f, 12.40f, 0.20f, 0.65f, 0.0f, true, 0.0f);
    addProp(PROP_CONE, 16.65f, 9.55f, 0.20f, 0.65f, 0.0f, true, 0.0f);
    addProp(PROP_CONE, 17.80f, 10.05f, 0.20f, 0.65f, 0.0f, true, 0.0f);
    addProp(PROP_CONE, 4.80f, 7.80f,  0.20f, 0.65f, 0.0f, true, 0.0f);

    // 6. 工业声光爆闪警示灯杆（兼具动态点光源效果）
    addProp(PROP_BEACON_AMBER, 8.60f, 16.10f, 0.13f, 1.88f, 0.0f, true, 0.0f);  // 储罐区黄灯（robot01可见）
    addProp(PROP_BEACON_RED,   17.30f, 8.25f, 0.13f, 1.88f, 0.0f, true, 1.5f);  // 反应釜泄漏红灯（robot02可见）
    addProp(PROP_BEACON_AMBER, 15.60f, 18.20f, 0.13f, 1.88f, 0.0f, true, 3.1f); // 危化桶区黄灯
    addProp(PROP_BEACON_AMBER, 5.20f, 6.20f,  0.13f, 1.88f, 0.0f, true, 4.4f);  // 装卸区黄灯

    // 7. 工业防爆设备箱（3D 透视六面体）
    addProp(PROP_CRATE, 9.10f, 10.40f, 0.42f, 0.72f, 0.0f, true, 0.0f);  // 主大道右中景
    addProp(PROP_CRATE, 18.60f, 16.20f, 0.42f, 0.72f, 0.0f, true, 0.0f);
    addProp(PROP_CRATE, 3.20f, 3.60f,  0.42f, 0.72f, 0.0f, true, 0.0f);
    addProp(PROP_CRATE, 6.40f, 3.80f,  0.42f, 0.72f, 0.0f, true, 0.0f);

    // 8. 阀门泄漏/安全泄压动态蒸汽烟羽（非碰撞）
    addProp(PROP_STEAM, 17.90f, 7.85f, 0.55f, 1.75f, 1.25f, false, 0.0f); // 反应釜 1 法兰泄漏蒸汽
    addProp(PROP_STEAM, 8.05f, 16.75f, 0.45f, 1.45f, 1.50f, false, 2.2f); // 储罐 4 顶部安全阀泄压蒸汽
}

uint8_t WorkshopWorld::CellAt(int gx, int gy) const
{
    if(gx < 0 || gx >= kGridSize || gy < 0 || gy >= kGridSize)
    {
        return CELL_WALL_CONCRETE;
    }
    return grid_[gy][gx];
}

bool WorkshopWorld::IsSolidCell(int gx, int gy) const
{
    return IsWallCell(CellAt(gx, gy));
}

WorkshopWorld::SpawnPose WorkshopWorld::GetSpawnPose(const std::string& robotCode) const
{
    if(robotCode.empty() || robotCode == "robot01" || robotCode == "robot1")
    {
        // 主巡检大道西端，面朝正东：立柱/储罐/警示灯/危化桶/锥桶/防爆门尽收眼底
        return SpawnPose{2.45f, 13.50f, 0.0f};
    }
    if(robotCode == "robot02" || robotCode == "robot2")
    {
        // 南主通道，面朝东南反应釜与阀门泄漏区：仪表控制墙/反应釜/红灯/蒸汽烟羽
        return SpawnPose{12.00f, 6.60f, 0.12f};
    }
    if(robotCode == "robot03" || robotCode == "robot3")
    {
        // 北主通道，面朝东北危化桶存储区
        return SpawnPose{12.00f, 19.20f, -0.35f};
    }

    // 其它设备号按简单哈希在 4 个安全巡检位之间分配
    uint32_t h = 2166136261u;
    for(size_t i = 0; i < robotCode.size(); ++i)
    {
        h ^= static_cast<uint8_t>(robotCode[i]);
        h *= 16777619u;
    }
    static const SpawnPose kSpawns[4] = {
        { 2.45f, 13.50f,  0.00f },
        {12.00f,  6.60f,  0.12f },
        {12.00f, 19.20f, -0.35f },
        {21.20f, 13.50f,  3.14159f }
    };
    return kSpawns[h & 3u];
}

void WorkshopWorld::ResolveMovement(float oldX, float oldY,
                                    float reqX, float reqY,
                                    float radius,
                                    float& outX, float& outY,
                                    bool& collided) const
{
    (void)oldX;
    (void)oldY;
    float x = reqX;
    float y = reqY;
    collided = false;

    const float minBound = kCellSize + radius;
    const float maxBound = kWorldSize - kCellSize - radius;

    // 3 轮位置松弛：光滑处理墙角与多障碍物同时接触
    for(int iter = 0; iter < 3; ++iter)
    {
        if(x < minBound) { x = minBound; collided = true; }
        if(x > maxBound) { x = maxBound; collided = true; }
        if(y < minBound) { y = minBound; collided = true; }
        if(y > maxBound) { y = maxBound; collided = true; }

        // 1. 圆形底盘 vs 附近固体网格墙/立柱 (Circle vs AABB)
        int gxCenter = static_cast<int>(std::floor(x / kCellSize));
        int gyCenter = static_cast<int>(std::floor(y / kCellSize));
        for(int gy = gyCenter - 1; gy <= gyCenter + 1; ++gy)
        {
            for(int gx = gxCenter - 1; gx <= gxCenter + 1; ++gx)
            {
                if(!IsSolidCell(gx, gy)) continue;
                float minX = gx * kCellSize;
                float maxX = (gx + 1) * kCellSize;
                float minY = gy * kCellSize;
                float maxY = (gy + 1) * kCellSize;

                float nearX = ClampF(x, minX, maxX);
                float nearY = ClampF(y, minY, maxY);
                float dx = x - nearX;
                float dy = y - nearY;
                float dist2 = dx * dx + dy * dy;
                if(dist2 < radius * radius)
                {
                    collided = true;
                    float dist = std::sqrt(dist2);
                    if(dist > 1e-5f)
                    {
                        float push = radius - dist;
                        x += (dx / dist) * push;
                        y += (dy / dist) * push;
                    }
                    else
                    {
                        // 极少数情况圆心落入格子内部，沿最近边推出
                        float dL = std::fabs(x - minX);
                        float dR = std::fabs(maxX - x);
                        float dB = std::fabs(y - minY);
                        float dT = std::fabs(maxY - y);
                        float m = std::min(std::min(dL, dR), std::min(dB, dT));
                        if(m == dL)      x = minX - radius;
                        else if(m == dR) x = maxX + radius;
                        else if(m == dB) y = minY - radius;
                        else             y = maxY + radius;
                    }
                }
            }
        }

        // 2. 圆形底盘 vs 3D 场景障碍物（储罐/反应釜/铁桶/立柱/锥桶/设备箱）
        for(size_t i = 0; i < props_.size(); ++i)
        {
            const Prop& p = props_[i];
            if(!p.solid) continue;

            if(p.type == PROP_CRATE)
            {
                float minX = p.x - p.radius;
                float maxX = p.x + p.radius;
                float minY = p.y - p.radius;
                float maxY = p.y + p.radius;
                float nearX = ClampF(x, minX, maxX);
                float nearY = ClampF(y, minY, maxY);
                float dx = x - nearX;
                float dy = y - nearY;
                float dist2 = dx * dx + dy * dy;
                if(dist2 < radius * radius)
                {
                    collided = true;
                    float dist = std::sqrt(dist2);
                    if(dist > 1e-5f)
                    {
                        float push = radius - dist;
                        x += (dx / dist) * push;
                        y += (dy / dist) * push;
                    }
                }
            }
            else
            {
                float minDist = radius + p.radius;
                float dx = x - p.x;
                float dy = y - p.y;
                float dist2 = dx * dx + dy * dy;
                if(dist2 < minDist * minDist)
                {
                    collided = true;
                    float dist = std::sqrt(dist2);
                    if(dist > 1e-5f)
                    {
                        float push = minDist - dist;
                        x += (dx / dist) * push;
                        y += (dy / dist) * push;
                    }
                    else
                    {
                        x += minDist;
                    }
                }
            }
        }
    }

    outX = x;
    outY = y;
}

WorkshopWorld::RayHit WorkshopWorld::CastWallRay(float ox, float oy,
                                                 float dx, float dy,
                                                 float maxDist) const
{
    RayHit res;
    res.hit = false;
    res.dist = maxDist;
    res.cell = CELL_WALL_CONCRETE;
    res.side = 0;
    res.wall_u = 0.0f;
    res.hit_x = ox + dx * maxDist;
    res.hit_y = oy + dy * maxDist;

    // 转换到网格坐标（1 格 = 1.0）
    float gxPos = ox / kCellSize;
    float gyPos = oy / kCellSize;
    int mapX = static_cast<int>(std::floor(gxPos));
    int mapY = static_cast<int>(std::floor(gyPos));

    float deltaDistX = (std::fabs(dx) < 1e-7f) ? 1e30f : std::fabs(1.0f / dx);
    float deltaDistY = (std::fabs(dy) < 1e-7f) ? 1e30f : std::fabs(1.0f / dy);

    int stepX = 0, stepY = 0;
    float sideDistX = 0.0f, sideDistY = 0.0f;

    if(dx < 0.0f)
    {
        stepX = -1;
        sideDistX = (gxPos - static_cast<float>(mapX)) * deltaDistX;
    }
    else
    {
        stepX = 1;
        sideDistX = (static_cast<float>(mapX + 1) - gxPos) * deltaDistX;
    }

    if(dy < 0.0f)
    {
        stepY = -1;
        sideDistY = (gyPos - static_cast<float>(mapY)) * deltaDistY;
    }
    else
    {
        stepY = 1;
        sideDistY = (static_cast<float>(mapY + 1) - gyPos) * deltaDistY;
    }

    const float maxGridDist = maxDist / kCellSize;
    int side = 0;

    for(int step = 0; step < 64; ++step)
    {
        float curDist = 0.0f;
        if(sideDistX < sideDistY)
        {
            curDist = sideDistX;
            sideDistX += deltaDistX;
            mapX += stepX;
            side = 0;
        }
        else
        {
            curDist = sideDistY;
            sideDistY += deltaDistY;
            mapY += stepY;
            side = 1;
        }

        if(curDist > maxGridDist)
        {
            break;
        }

        uint8_t cell = CellAt(mapX, mapY);
        if(IsWallCell(cell))
        {
            float worldDist = curDist * kCellSize;
            res.hit = true;
            res.dist = (worldDist < 0.02f) ? 0.02f : worldDist;
            res.cell = cell;
            res.side = side;
            res.hit_x = ox + dx * res.dist;
            res.hit_y = oy + dy * res.dist;

            float wallCoord = (side == 0) ? (res.hit_y / kCellSize) : (res.hit_x / kCellSize);
            float u = wallCoord - std::floor(wallCoord);
            // 保证正对不同朝向的墙面时，标识与文字方向一致不镜像
            if((side == 0 && dx > 0.0f) || (side == 1 && dy < 0.0f))
            {
                u = 1.0f - u;
            }
            res.wall_u = ClampF(u, 0.0f, 0.9999f);
            return res;
        }
    }

    return res;
}

float WorkshopWorld::CastObstacleRay(float ox, float oy, float dx, float dy, float maxDist) const
{
    RayHit wall = CastWallRay(ox, oy, dx, dy, maxDist);
    float best = wall.hit ? wall.dist : maxDist;

    for(size_t i = 0; i < props_.size(); ++i)
    {
        const Prop& p = props_[i];
        if(!p.solid) continue;

        float d = best;
        if(p.type == PROP_CRATE)
        {
            d = IntersectRayAabb(ox, oy, dx, dy,
                                 p.x - p.radius, p.y - p.radius,
                                 p.x + p.radius, p.y + p.radius,
                                 best);
        }
        else
        {
            d = IntersectRayCircle(ox, oy, dx, dy, p.x, p.y, p.radius, best);
        }
        if(d < best) best = d;
    }
    return best;
}

float WorkshopWorld::MeasureForwardClearance(float x, float y, float yaw) const
{
    static const float kOffsets[7] = {
        -0.48f, -0.32f, -0.16f, 0.0f, 0.16f, 0.32f, 0.48f
    };
    float best = 12.0f;
    for(int i = 0; i < 7; ++i)
    {
        float a = yaw + kOffsets[i];
        float d = CastObstacleRay(x, y, std::cos(a), std::sin(a), 12.0f);
        if(d < best) best = d;
    }
    float clear = best - kRobotRadius;
    return (clear > 0.0f) ? clear : 0.0f;
}

const char* WorkshopWorld::ZoneNameAt(float x, float y) const
{
    if(y >= 12.0f && y <= 15.0f) return "MAIN CORRIDOR";
    if(x >= 10.5f && x <= 13.5f) return "CROSS AISLE";
    if(x < 10.5f && y > 15.0f)   return "BAY-A TANK FARM";
    if(x > 13.5f && y > 15.0f)   return "BAY-B DRUM ZONE";
    if(x > 13.5f && y < 12.0f)   return "BAY-C REACTOR";
    return "BAY-D LOADING";
}
