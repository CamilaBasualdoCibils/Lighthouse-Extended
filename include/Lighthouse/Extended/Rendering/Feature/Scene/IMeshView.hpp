#pragma once

#include "Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp"
#include <cstdint>
namespace Lighthouse
{
    struct MeshPage {
    MeshPageID id;

    RenderGraphBuffer vertices;
    RenderGraphBuffer indices;

    RenderGraphBuffer meshes;
    RenderGraphBuffer instances;
    RenderGraphBuffer transforms;
    RenderGraphBuffer materials;

    uint32_t meshCount;
    uint32_t instanceCount;

    uint64_t geometryRevision;
    uint64_t instanceRevision;
    uint64_t materialRevision;
};
class IMeshView {
public:
    virtual ~IMeshView() = default;

    virtual std::span<const MeshPage> BuildGraph(
        RenderGraph& graph
    ) = 0;
};
};