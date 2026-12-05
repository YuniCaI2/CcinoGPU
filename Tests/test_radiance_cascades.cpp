#include <gtest/gtest.h>
#include "Tests/TestContext.h"
#include "Demo/RadianceCascades/RC.h"
#include "Demo/RadianceCascades/Tracing.h"

namespace {
    struct RCTestPixel { Ccino::Vec4 rgba; };
}

TEST(RadianceCascadesTest, DirectionAverageAndSpatialInterpolation) {
    DestroyTestContextIfInitialized();
    Ccino::Context ctx;
    ASSERT_TRUE(ctx.Init({}));
    auto* graph = ctx.CreateRGBuilder("RCGatherTest");
    auto atlas = graph->CreateTransientTexture2D({.width=8, .height=8, .format=Ccino::TextureFormat::RGBA16_Float,
                                                  .usage=Ccino::TextureUsage::Storage});
    auto buffer = ctx.CreateBuffer({.size=2 * sizeof(RCTestPixel)});
    auto bufferID = graph->CreateExternalBuffer(buffer);
    graph->AddPass<"RCGatherTestFill">([&](Ccino::RGBuilder& rg, RID& pass) {
        auto image = rg.StoreUAV<Ccino::ViewType::Float>(atlas, pass);
        rg.AddCS<{8, 8, 1}>([=]() {
            Ccino::IVec2 p(Ccino::ComputeGlobalID.x, Ccino::ComputeGlobalID.y);
            Ccino::IVec2 probe = p / 4;
            int k = (p.x % 4) * 4 + p.y % 4;
            image.Store(p, Ccino::Vec4(probe.x, probe.y, k, float(2 * probe.x + probe.y + k) / 32.0f));
        }, {1, 1, 1});
    });
    graph->AddPass<"RCGatherTestRead">([&](Ccino::RGBuilder& rg, RID& pass) {
        auto image = rg.LoadUAV<Ccino::ViewType::Float>(atlas, pass);
        auto outData = rg.Write<RCTestPixel>(bufferID, pass);
        rg.AddCS<{1, 1, 1}>([=]() {
            outData[0].rgba = RC::Tracing::GatherCone(image, Ccino::Vec2(0.375f, 0.625f), Ccino::IVec2(2), 4, 4);
            outData[1].rgba = RC::Tracing::GatherCone(image, Ccino::Vec2(0.0f, 1.0f), Ccino::IVec2(2), 4, 12);
        }, {1, 1, 1});
    });
    graph->Run();
    ctx.GetRHIContext().Tick();
    RCTestPixel values[2]{};
    buffer->Readback(values);
    EXPECT_EQ(values[0].rgba, Ccino::Vec4(0.25f, 0.75f, 5.5f, 6.75f / 32.0f));
    EXPECT_EQ(values[1].rgba, Ccino::Vec4(0.0f, 1.0f, 13.5f, 14.5f / 32.0f));
    ctx.DestroyRGBuilder("RCGatherTest");
    buffer.Reset();
    ctx.Destroy();
}

TEST(RadianceCascadesTest, ThinFilterInnerEmitterAndSingleFrameComposite) {
    DestroyTestContextIfInitialized();
    Ccino::Context ctx;
    ASSERT_TRUE(ctx.Init({}));
    const RC::SceneCreateInfo canvas{51, 39}; // neither complete atlas tiles nor whole workgroups
    RC::Scene scene;
    uint64_t frame = 0;
    auto buffer = ctx.CreateBuffer({.size=uint32_t(canvas.width * canvas.height * sizeof(RCTestPixel))});
    std::vector<RCTestPixel> pixels(canvas.width * canvas.height);
    auto draw = [&](const RC::BrushInfo& brush) {
        Ccino::RGBuilder graph;
        graph.Init(&ctx.GetRHIContext());
        if (frame == 0) scene.Init(ctx, graph, canvas);
        RID imageID = scene.AddAllPass(ctx, graph, brush, frame);
        RID bufferID = graph.CreateExternalBuffer(buffer);
        graph.AddPass<"RCFrameTestRead">([&](Ccino::RGBuilder& rg, RID& pass) {
            auto image = rg.LoadUAV<Ccino::ViewType::Float>(imageID, pass);
            auto outData = rg.Write<RCTestPixel>(bufferID, pass);
            auto width = canvas.width;
            auto height = canvas.height;
            rg.AddCS<{8, 8, 1}>([=]() {
                auto x = Ccino::ComputeGlobalID.x;
                auto y = Ccino::ComputeGlobalID.y;
                if (x >= width || y >= height) return;
                outData[y * width + x].rgba = image.Load(Ccino::IVec2(x, y));
            }, {(width + 7) / 8, (height + 7) / 8, 1});
        });
        graph.Run();
        ctx.GetRHIContext().Tick();
        buffer->Readback(pixels.data());
        graph.Destroy();
        ++frame;
    };
    auto pixel = [&](int x, int y) { return pixels[y * canvas.width + x].rgba; };
    draw({});
    auto base = pixel(0, 0);
    EXPECT_NEAR(base.x, 0.3f, 0.001f);
    EXPECT_EQ(base.w, 1.0f);

    draw({{25, 19}, {0.0f, 1.0f, 0.0f, 0.5f}, 100.0f, true});
    for (const auto& p : pixels) { // No re-hit on successive pixels or at cascade boundaries.
        EXPECT_NEAR(p.rgba.y, base.y + 128.0f / 255.0f, 0.001f);
        EXPECT_EQ(p.rgba.x, base.x);
        EXPECT_EQ(p.rgba.w, base.w);
    }
    draw({{29, 19}, {1.0f, 0.0f, 0.0f, 1.0f}, 4.0f, true});
    EXPECT_NEAR(pixel(29, 19).x, base.x + 1.0f, 0.001f); // Hit the opaque light before terminating.
    EXPECT_EQ(pixel(29, 19).y, base.y);
    auto lit = pixel(17, 19); // Emitter outside every contributing C0 probe's near interval.
    EXPECT_GT(lit.x, base.x + 0.005f);
    EXPECT_LT(lit.x, base.x + 0.51f); // Far radiance passes through the filter.
    auto saved = pixels;
    draw({});
    for (size_t i = 0; i < pixels.size(); ++i) EXPECT_EQ(pixels[i].rgba, saved[i].rgba);
    draw({{25, 19}, {0.0f, 0.0f, 0.0f, 1.0f}, 100.0f, true});
    for (const auto& p : pixels) EXPECT_EQ(p.rgba, base);
    scene.Destroy();
    buffer.Reset();
    ctx.Destroy();
}
