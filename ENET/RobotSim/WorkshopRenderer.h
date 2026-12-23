#ifndef WORKSHOP_RENDERER_H
#define WORKSHOP_RENDERER_H

#include <memory>
#include "SimRobot.h"

struct AVFrame;
class WorkshopWorld;

// Off-screen camera for the simulated robot. Construct and destroy on the encoding thread.
class WorkshopRenderer
{
public:
    WorkshopRenderer(int width, int height, const WorkshopWorld& world);
    ~WorkshopRenderer();
    void Render(AVFrame& frame, const SimRobot::Snapshot& pose);

private:
    struct Scene;
    std::unique_ptr<Scene> scene_;
};

#endif
