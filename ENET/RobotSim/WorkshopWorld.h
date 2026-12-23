#ifndef _WORKSHOP_WORLD_H_
#define _WORKSHOP_WORLD_H_

#include <cstdint>
#include <string>
#include <vector>

// 危化品车间 3D 仿真世界：
// - 统一供 SimRobot（碰撞/滑墙物理 + 前向障碍测距）与 WorkshopRenderer（3D 实时渲染 + LiDAR 小地图）共享；
// - 尺寸：16x16 栅格，每格 1.5m（24m x 24m 厂房），层高 3.5m，机器人车载摄像头高度 1.05m。
class WorkshopWorld
{
public:
    static const int   kGridSize    = 16;
    static constexpr float kCellSize    = 1.5f;
    static constexpr float kWorldSize   = kGridSize * kCellSize; // 24.0m
    static constexpr float kWallHeight  = 3.50f;
    static constexpr float kCamHeight   = 1.05f;
    static constexpr float kRobotRadius = 0.36f;

    enum CellType : uint8_t
    {
        CELL_FLOOR_CONCRETE = 0, // 普通混凝土地面
        CELL_WALL_CONCRETE  = 1, // 混凝土外墙（带黄黑安全踢脚线）
        CELL_WALL_PIPES     = 2, // 工业管廊墙（黄/绿/红三色危化品管道）
        CELL_WALL_PANEL     = 3, // 仪表阀门控制墙（压力表/状态灯/急停阀）
        CELL_WALL_HAZMAT    = 4, // 危化品警示墙（黄色菱形危化标识 + DANGER 条）
        CELL_WALL_DOOR      = 5, // 工业卷帘防爆门
        CELL_PILLAR         = 6, // 厂房承重混凝土柱（黄黑斜纹防撞包裹）
        CELL_FLOOR_WALKWAY  = 7, // 绿色/黄色安全巡检主通道
        CELL_FLOOR_HAZARD   = 8  // 储罐/反应釜防泄漏围堰地面
    };

    enum PropType : uint8_t
    {
        PROP_TANK = 0,        // 大型不锈钢危化品立式储罐
        PROP_REACTOR,         // 高压反应釜
        PROP_DRUM_YELLOW,     // 200L 黄色危化品铁桶
        PROP_DRUM_BLUE,       // 200L 蓝色化工原料桶
        PROP_DRUM_RED,        // 200L 红色易燃品桶
        PROP_BOLLARD,         // 黄黑防撞护栏立柱
        PROP_CONE,            // 橙白反光警示锥桶
        PROP_BEACON_RED,      // 红色爆闪声光报警灯杆（附带动态红光源）
        PROP_BEACON_AMBER,    // 琥珀色警示旋转灯杆（附带动态黄光源）
        PROP_CRATE,           // 工业防爆设备箱（3D 方盒）
        PROP_STEAM            // 阀门泄漏白色/淡黄蒸汽烟羽（非碰撞粒子源）
    };

    struct Prop
    {
        PropType type;
        float x;
        float y;
        float radius;   // 圆柱/圆锥底面半径，或方盒半宽
        float height;   // 物体总高度 (m)
        float base_z;   // 底部离地高度 (m，通常为 0；蒸汽源为阀门高度)
        bool  solid;    // 是否参与底盘碰撞与 LiDAR 测距
        float phase;    // 动画相位（爆闪灯/蒸汽）
    };

    struct SpawnPose
    {
        float x;
        float y;
        float yaw;
    };

    struct RayHit
    {
        bool    hit;
        float   dist;       // 沿射线实际距离 (m)
        uint8_t cell;       // 命中的墙格类型
        int     side;       // 0 = 命中 X 侧墙面 (东/西), 1 = 命中 Y 侧墙面 (南/北)
        float   wall_u;     // 墙面水平纹理坐标 [0, 1)
        float   hit_x;
        float   hit_y;
    };

    WorkshopWorld();

    static bool IsWallCell(uint8_t c) { return c >= CELL_WALL_CONCRETE && c <= CELL_PILLAR; }

    uint8_t CellAt(int gx, int gy) const;
    bool    IsSolidCell(int gx, int gy) const;
    const std::vector<Prop>& Props() const { return props_; }

    // 不同设备号分配不同巡检出生点，多画面分屏天然呈现不同工区视角
    SpawnPose GetSpawnPose(const std::string& robotCode) const;

    // 圆形底盘与墙体/立柱/储罐/油桶/设备箱的碰撞消解与平滑滑墙
    void ResolveMovement(float oldX, float oldY,
                         float reqX, float reqY,
                         float radius,
                         float& outX, float& outY,
                         bool& collided) const;

    // DDA 网格墙体射线（供 3D 墙体渲染）
    RayHit CastWallRay(float ox, float oy, float dx, float dy, float maxDist = 40.0f) const;

    // 墙体 + 3D 障碍物联合射线（供前向避障测距与 LiDAR 雷达小地图）
    float CastObstacleRay(float ox, float oy, float dx, float dy, float maxDist = 14.0f) const;

    // 车体正前方 ±28° 扇区最近障碍物净距 (m)
    float MeasureForwardClearance(float x, float y, float yaw) const;

    // 查询当前坐标所处车间工区名（用于画面工业 OSD）
    const char* ZoneNameAt(float x, float y) const;

private:
    uint8_t grid_[kGridSize][kGridSize];
    std::vector<Prop> props_;
};

#endif
