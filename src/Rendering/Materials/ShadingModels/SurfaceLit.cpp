#include <Lighthouse/Extended/EmbeddedResources.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialBuilder.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialConversionBuilder.hpp>

namespace Lighthouse::Extended::Materials
{
namespace
{
void AddNormalAndEmissiveInputs(MaterialBuilder& builder)
{
  builder.AddTextureParameter("normalTexture", Float4(0.5f, 0.5f, 1.0f, 1.0f));
  builder.AddNode("mappedNormal", {.definition = "lighthouse.texture.normal",
      .inputs = {{"Scale", builder.AddParameter("NormalScale", 1.0f)},
                 {"Sample", builder.SampleTexture("normalSample", "normalTexture")}}});
  builder.MapOutput("Normal", NodeOutput{"mappedNormal", "Result"});

  builder.AddTextureParameter("emissiveTexture", Float4(1.0f));
  builder.AddNode("emissiveColor", {.definition = "lighthouse.texture.color",
      .inputs = {{"Factor", builder.AddParameter("Emissive", Float3(0.0f))},
                 {"Sample", builder.SampleTexture("emissiveSample", "emissiveTexture")}}});
  builder.MapOutput("Emissive", NodeOutput{"emissiveColor", "Result"});
}
}

void RegisterSurfaceLitModels(MaterialSystem& system)
{
  system.Register(ShadingModel{.id = "lighthouse.lambert", .domain = "lighthouse.surface",
      .shadingType = "lighthouse.lit", .inputType = "LambertInputs", .function = "BuildLambert",
      .inputs = {{"Color", {ValueType::Float3, Float3(1.0f)}},
                 {"Normal", {ValueType::Float3, Float3(0, 0, 1)}},
                 {"Emissive", {ValueType::Float3, Float3(0)}}},
      .implementation = {"lighthouse_lambert", ExtendedEmbedded::ReadText("graph/ShadingModels/Lambert.slang")},
      .convertToUnlit = [](MaterialConversionBuilder& builder) { builder.MapOutput("Color", "Color"); },
      .buildDefaultMaterial = [](MaterialBuilder& builder)
      {
        builder.AddTexturedColor("Color", "Color");
        AddNormalAndEmissiveInputs(builder);
      }});
  system.Register(ShadingModel{.id = "lighthouse.phong", .domain = "lighthouse.surface",
      .shadingType = "lighthouse.lit", .inputType = "PhongInputs", .function = "BuildPhong",
      .inputs = {{"DiffuseColor", {ValueType::Float3, Float3(1.0f)}},
                 {"SpecularColor", {ValueType::Float3, Float3(1.0f)}},
                 {"Shininess", {ValueType::Float, 32.0f}},
                 {"Normal", {ValueType::Float3, Float3(0, 0, 1)}},
                 {"Emissive", {ValueType::Float3, Float3(0)}}},
      .implementation = {"lighthouse_phong", ExtendedEmbedded::ReadText("graph/ShadingModels/Phong.slang")},
      .convertToUnlit = [](MaterialConversionBuilder& builder) { builder.MapOutput("DiffuseColor", "Color"); },
      .buildDefaultMaterial = [](MaterialBuilder& builder)
      {
        builder.AddTexturedColor("DiffuseColor", "DiffuseColor");
        AddNormalAndEmissiveInputs(builder);
        builder.MapOutput("SpecularColor", builder.AddParameter("SpecularColor", Float3(1)));
        builder.MapOutput("Shininess", builder.AddParameter("Shininess", 32.0f));
      }});
  system.Register(ShadingModel{.id = "lighthouse.cook_torrance", .domain = "lighthouse.surface",
      .shadingType = "lighthouse.lit", .inputType = "CookTorranceInputs", .function = "BuildCookTorrance",
      .inputs = {{"BaseColor", {ValueType::Float3, Float3(1.0f)}},
                 {"Metallic", {ValueType::Float, 0.0f}},
                 {"Roughness", {ValueType::Float, 0.5f}},
                 {"Opacity", {ValueType::Float, 1.0f}},
                 {"Normal", {ValueType::Float3, Float3(0, 0, 1)}},
                 {"Emissive", {ValueType::Float3, Float3(0)}}},
      .implementation = {"lighthouse_cook_torrance", ExtendedEmbedded::ReadText("graph/ShadingModels/CookTorrance.slang")},
      .convertToUnlit = [](MaterialConversionBuilder& builder)
      {
        builder.MapOutput("BaseColor", "Color");
        builder.MapOutput("Opacity", "Opacity");
      },
      .buildDefaultMaterial = [](MaterialBuilder& builder)
      {
        builder.AddTexturedColor("BaseColor", "BaseColor");
        AddNormalAndEmissiveInputs(builder);
        builder.AddTextureParameter("metallicTexture", Float4(1));
        builder.AddTextureParameter("roughnessTexture", Float4(1));
        builder.AddTexturedFactor("Metallic", 0.0f, builder.SampleTexture("metallicInput", "metallicTexture"),
                                 2.0f, "Metallic");
        builder.AddTexturedFactor("Roughness", 0.5f, builder.SampleTexture("roughnessInput", "roughnessTexture"),
                                 1.0f, "Roughness");
        builder.AddNode("opacitySample", {.definition = "lighthouse.texture.channel",
            .inputs = {{"Channel", Value(3.0f)}, {"Factor", builder.AddParameter("Opacity", 1.0f)},
                       {"Sample", NodeOutput{"albedoSample", "Result"}}}});
        builder.MapOutput("Opacity", NodeOutput{"opacitySample", "Result"});
      }});
}
}
