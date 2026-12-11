#pragma once

#include "Component.hpp"
#include <Lighthouse/Engine/Rendering/RenderView.hpp>

namespace Lighthouse
{
struct XROriginComponent
{
  RenderViewHandle xrView;
};

inline void RemapSceneImportReferences(XROriginComponent& origin, const SceneImportEntityMapping&)
{
  origin.xrView = {};
}
}
