#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>
#include <Lighthouse/Extended/EmbeddedResources.hpp>

namespace Lighthouse::Extended::Materials
{
void RegisterSurfaceUnlitModel(MaterialSystem& system)
{
  system.Register(ShadingModel{.id = "lighthouse.unlit.standard", .domain = "lighthouse.surface",
      .shadingType = "lighthouse.unlit", .inputType = "StandardUnlitInputs", .function = "ShadeUnlit",
      .inputs = {{"Color", {ValueType::Float3, Float3(1.0f), "Linear RGB"}},
                 {"Opacity", {ValueType::Float, 1.0f, "Opacity"}}},
      .implementation = {"lighthouse_surface_unlit_model", ExtendedEmbedded::ReadText("graph/ShadingModels/SurfaceUnlit.slang")},
      .convertToUnlit = [](MaterialConversionBuilder&) {}});
}
}
