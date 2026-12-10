#include <Lighthouse/Extended/EmbeddedResources.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>

namespace Lighthouse::Extended::Materials
{
void RegisterSurfaceLitModels(MaterialSystem& system)
{
  system.Register(ShadingModel{.id = "lighthouse.lambert", .domain = "lighthouse.surface",
      .shadingType = "lighthouse.lit", .inputType = "LambertInputs", .function = "BuildLambert",
      .inputs = {{"Color", {ValueType::Float3, Float3(1.0f)}}},
      .implementation = {"lighthouse_lambert", ExtendedEmbedded::ReadText("graph/ShadingModels/Lambert.slang")}});
  system.Register(ShadingModel{.id = "lighthouse.phong", .domain = "lighthouse.surface",
      .shadingType = "lighthouse.lit", .inputType = "PhongInputs", .function = "BuildPhong",
      .inputs = {{"DiffuseColor", {ValueType::Float3, Float3(1.0f)}},
                 {"SpecularColor", {ValueType::Float3, Float3(1.0f)}},
                 {"Shininess", {ValueType::Float, 32.0f}}},
      .implementation = {"lighthouse_phong", ExtendedEmbedded::ReadText("graph/ShadingModels/Phong.slang")}});
  system.Register(ShadingModel{.id = "lighthouse.cook_torrance", .domain = "lighthouse.surface",
      .shadingType = "lighthouse.lit", .inputType = "CookTorranceInputs", .function = "BuildCookTorrance",
      .inputs = {{"BaseColor", {ValueType::Float3, Float3(1.0f)}},
                 {"Metallic", {ValueType::Float, 0.0f}},
                 {"Roughness", {ValueType::Float, 0.5f}}},
      .implementation = {"lighthouse_cook_torrance", ExtendedEmbedded::ReadText("graph/ShadingModels/CookTorrance.slang")}});
}
}
