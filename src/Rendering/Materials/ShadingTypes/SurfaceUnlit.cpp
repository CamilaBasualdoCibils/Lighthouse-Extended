#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>
#include <Lighthouse/Extended/EmbeddedResources.hpp>

namespace Lighthouse::Extended::Materials
{
void RegisterSurfaceUnlitType(MaterialSystem& system)
{
  system.Register(ShadingType{.id = "lighthouse.unlit", .domain = "lighthouse.surface",
      .resultType = "SurfaceUnlitResult",
      .contract = {"lighthouse_surface_unlit", ExtendedEmbedded::ReadText("graph/ShadingTypes/SurfaceUnlit.slang")}});
}
}
