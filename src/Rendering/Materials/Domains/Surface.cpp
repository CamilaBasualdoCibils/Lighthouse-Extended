#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>
#include <Lighthouse/Extended/EmbeddedResources.hpp>

namespace Lighthouse::Extended::Materials
{
void RegisterSurface(MaterialSystem& system)
{
  system.Register(MaterialDomain{.id = "lighthouse.surface",
      .contextType = "SurfaceContext", .stages = {"Evaluate"},
      .context = {"lighthouse_surface", ExtendedEmbedded::ReadText("graph/Domains/Surface.slang")}});
}
}
