#include <Lighthouse/Extended/EmbeddedResources.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>

namespace Lighthouse::Extended::Materials
{
void RegisterSurfaceLitType(MaterialSystem& system)
{
  system.Register(ShadingType{.id = "lighthouse.lit", .domain = "lighthouse.surface",
      .resultType = "SurfaceLitResult", .contract = {
          "lighthouse_surface_lit", ExtendedEmbedded::ReadText("graph/ShadingTypes/SurfaceLit.slang")}});
}
}
