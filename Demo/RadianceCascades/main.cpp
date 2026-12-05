#include "Demo/RadianceCascades/RC.h"
#include <SDL3/SDL.h>
#include <iostream>

int main() {
    const RC::SceneCreateInfo canvas{640, 480};
    Ccino::Context ctx;
    RHISettings settings{};
    settings.bUseSwapChain = true;
    settings.flightFrameCount = 2;
    settings.windowWidth = canvas.width;
    settings.windowHeight = canvas.height;
    if (!ctx.Init(settings)) return 1;

    auto* graph = ctx.CreateRGBuilder("RadianceCascades");
    RC::Scene scene;
    scene.Init(ctx, *graph, canvas);
    RC::BrushInfo brush{};
    uint64_t frameIndex = 0;
    RID output = scene.AddAllPass(ctx, *graph, brush, frameIndex);
    SDL_MouseButtonFlags lastButtons = 0;
    std::cout << "LMB: light | RMB: opaque wall | MMB: 50% filter | Esc: quit\n";
    graph->LoopRun(output, Ccino::LoopHooks{
        .onEvent = [](SDL_Event& e) { return e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE; },
        .onUpdate = [&](Ccino::FrameContext& frame) {
            frameIndex = frame.frameIndex;
            brush.isValid = false;
            float x, y;
            int w, h;
            auto buttons = SDL_GetMouseState(&x, &y) & (SDL_BUTTON_LMASK | SDL_BUTTON_RMASK | SDL_BUTTON_MMASK);
            auto* window = SDL_GetMouseFocus();
            if (buttons && window && SDL_GetWindowSize(window, &w, &h) && w > 0 && h > 0) {
                Ccino::IVec2 pos(int(x * canvas.width / w), int(y * canvas.height / h));
                brush.isValid = buttons != lastButtons || pos != brush.position;
                brush.position = pos;
                brush.radius = 8.0f;
                brush.color = (buttons & SDL_BUTTON_LMASK) ? Ccino::Vec4(1.0f, 0.65f, 0.2f, 1.0f)
                            : Ccino::Vec4(0.0f, 0.0f, 0.0f, (buttons & SDL_BUTTON_RMASK) ? 1.0f : 0.5f);
            }
            lastButtons = buttons;
        },
    });
    ctx.DestroyRGBuilder("RadianceCascades");
    scene.Destroy();
    ctx.Destroy();
}
