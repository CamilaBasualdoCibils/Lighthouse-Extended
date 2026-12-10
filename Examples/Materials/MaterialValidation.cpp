#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialConversionBuilder.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialBuilder.hpp>
#include <Lighthouse/Extended/Rendering/Materials/Serialization/MaterialYaml.hpp>
#include <Lighthouse/Extended/EmbeddedResources.hpp>

#include <Lighthouse/Engine/Assets/Assets.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <slang.h>
#include <slang-com-ptr.h>
#include <slang-cpp-prelude.h>
#include <stdexcept>

namespace
{
using namespace Lighthouse::Extended;
using namespace Lighthouse::Extended::Materials;

void Check(bool condition, std::string_view message)
{
  if (!condition)
    throw std::runtime_error(std::string(message));
}

void Reject(auto operation, std::string_view message)
{
  try
  {
    operation();
  }
  catch (const std::exception& error)
  {
    Check(std::string_view(error.what()).find(message) != std::string_view::npos,
          "Unexpected diagnostic: " + std::string(error.what()));
    return;
  }
  throw std::runtime_error("Expected rejection containing: " + std::string(message));
}

std::string ExampleSource(const MaterialModule& material)
{
  return "#define LIGHTHOUSE_MATERIAL_MODULE " + material.evaluation.name +
      "\n" +
      Lighthouse::ExtendedEmbedded::ReadText("examples/materials/Evaluate.slang");
}

class CpuEvaluation
{
public:
  explicit CpuEvaluation(const MaterialModule& material)
  {
    Check(SLANG_SUCCEEDED(slang::createGlobalSession(global_.writeRef())), "Slang initialization failed");
    slang::TargetDesc target;
    target.format = SLANG_SHADER_HOST_CALLABLE;
    slang::SessionDesc description;
    description.targets = &target;
    description.targetCount = 1;
    Check(SLANG_SUCCEEDED(global_->createSession(description, session_.writeRef())), "Slang session failed");

    for (const auto& dependency : material.dependencies)
      Load(dependency);
    Load(material.evaluation);
    auto* harness = Load({"evaluate_example", ExampleSource(material)});

    Slang::ComPtr<slang::IEntryPoint> entry;
    Check(SLANG_SUCCEEDED(harness->findEntryPointByName("EvaluateExample", entry.writeRef())),
          "Missing example entry point");
    slang::IComponentType* components[] = {harness, entry.get()};
    Slang::ComPtr<slang::IComponentType> program, executable;
    Require(session_->createCompositeComponentType(
        components, 2, program.writeRef(), diagnostics_.writeRef()));
    Require(program->link(executable.writeRef(), diagnostics_.writeRef()));
    Require(executable->getEntryPointHostCallable(0, 0, library_.writeRef(), diagnostics_.writeRef()));
    kernel_ = reinterpret_cast<ComputeFunc>(library_->findFuncByName("EvaluateExample"));
    Check(kernel_ != nullptr, "Missing compiled CPU evaluation function");
  }

  Float4 Run(const MaterialInstance& instance) const
  {
    const auto color = std::get<Float3>(instance.Get("Color"));
    Float4 input(color, 0.0f), output{};
    // Slang's CPU target represents StructuredBuffer and RWStructuredBuffer as
    // pointer/count pairs. Use the installed prelude for the exact ABI.
    struct Globals { StructuredBuffer<Float4> input; RWStructuredBuffer<Float4> output; };
    Globals globals{{&input, 1}, {&output, 1}};
    ComputeVaryingInput dispatch{};
    dispatch.endGroupID = {1, 1, 1};
    kernel_(&dispatch, nullptr, &globals);
    return output;
  }

private:
  slang::IModule* Load(const SlangSource& source)
  {
    const auto path = source.name + ".slang";
    auto* module = session_->loadModuleFromSourceString(
        source.name.c_str(), path.c_str(), source.source.c_str(), diagnostics_.writeRef());
    if (!module)
      Require(SLANG_FAIL);
    return module;
  }
  void Require(SlangResult result) const
  {
    if (SLANG_FAILED(result))
      throw std::runtime_error(diagnostics_ ?
          static_cast<const char*>(diagnostics_->getBufferPointer()) : "Slang CPU compilation failed");
  }
  Slang::ComPtr<slang::IGlobalSession> global_;
  Slang::ComPtr<slang::ISession> session_;
  Slang::ComPtr<slang::IBlob> diagnostics_;
  Slang::ComPtr<ISlangSharedLibrary> library_;
  ComputeFunc kernel_{};
};
}

int main()
try
{
  const std::filesystem::path assets(LIGHTHOUSE_MATERIALS_ASSETS);
  MaterialSystem materials;
  materials.RegisterBuiltins();
  const auto blank = materials.CreateMaterial("lighthouse.phong", "example.empty_phong");
  Check(blank.graph.outputs.empty() && blank.shadingModel == "lighthouse.phong",
        "Custom material must start with an empty graph");
  const auto first = materials.CreateMaterialInstance("lighthouse.cook_torrance");
  const auto second = materials.CreateMaterialInstance("lighthouse.cook_torrance", {{"Roughness", 0.25f}});
  Check(first != second && first.ResolveGraph() == second.ResolveGraph(), "Default graph was not reused");
  Check(first.ResolveTextureParameter("baseColor") == second.ResolveTextureParameter("metallicTexture"),
        "Identical fallback samples should share a texture resource");
  const auto defaultGraph = ParseMaterialYaml(YAML::Load(WriteMaterialYaml(*first.ResolveGraph())));
  Check(defaultGraph.textureParameters.at("baseColor").fallback == Float4(1) &&
        defaultGraph.graph.Nodes().at("albedoSample").textureParameter == "baseColor",
        "YAML did not round-trip the texture fallback or sample node");
  const auto compiledTextures = materials.Compile(defaultGraph).textureParameters;
  Check(compiledTextures.size() == 5 && compiledTextures.contains("normalTexture") &&
        compiledTextures.contains("emissiveTexture"),
        "Default material texture parameters were lost during compilation");
  const auto path = assets / "Materials/Red.material.yaml";
  Check(Lighthouse::Assets::LoadYAML(path).IsMap(), "YAML asset API failed");

  auto red = materials.LoadMaterial(path);
  auto paint = red->Instantiate({{"Color", Float3(1, 0, 0)}});
  auto yamlPaint = materials.LoadMaterialInstance(assets / "Materials/Red.instance.yaml", red);
  auto module = materials.Compile(*red.ResolveGraph());
  Check(module.domain == "lighthouse.surface" && module.shadingType == "lighthouse.unlit" &&
        module.shadingModel == "lighthouse.unlit.standard", "Wrong material contract");
  const auto roundTrip = ParseMaterialYaml(YAML::Load(WriteMaterialYaml(*red.ResolveGraph())));
  Check(materials.Compile(roundTrip).evaluation.source == module.evaluation.source,
        "YAML material round-trip changed the compiled graph");
  Check(roundTrip.shadingModel == module.shadingModel, "YAML round-trip lost the shading model");
  auto invalidYaml = YAML::Load(WriteMaterialYaml(roundTrip));
  invalidYaml.remove("shadingModel");
  Reject([&] { ParseMaterialYaml(invalidYaml); }, "shadingModel");
  invalidYaml = YAML::Load(WriteMaterialYaml(roundTrip));
  invalidYaml["outputs"]["Color"]["value"] = 0.0f;
  Reject([&] { ParseMaterialYaml(invalidYaml); }, "exactly one of value, parameter, or node");

  const auto malformedPath = std::filesystem::temp_directory_path() /
      ("lighthouse-invalid-yaml-" + std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count()) + ".yaml");
  struct RemoveFixture
  {
    std::filesystem::path path;
    ~RemoveFixture() { std::error_code error; std::filesystem::remove(path, error); }
  } removeFixture{malformedPath};
  auto lazy = materials.LoadMaterial(malformedPath);
  {
    std::ofstream fixture(malformedPath);
    fixture << "version: [";
    Check(bool(fixture), "Failed to write malformed YAML fixture");
  }
  Reject([&] { lazy.ResolveGraph(); }, malformedPath.filename().string());
  Reject([&] { lazy.ResolveGraph(); }, "line");

  auto probeDependencies = module.dependencies;
  probeDependencies.push_back(module.evaluation);
  const auto probe = CompileSlang({"example_probe",
      "#define LIGHTHOUSE_EXAMPLE_RASTER_CONTRACT\n" + ExampleSource(module)},
      Lighthouse::ShaderStage::Fragment, "ProbeMaterial", probeDependencies);
  Check(!probe.GetSPIRV().empty(), "Independent shader contract failed to link the material");

  const CpuEvaluation evaluate(module);
  Check(evaluate.Run(*paint.GetGraphInstance()) == Float4(1, 0, 0, 1), "Red material produced wrong RGBA");
  Check(evaluate.Run(*yamlPaint.GetGraphInstance()) == Float4(1, 0, 0, 1), "YAML instance produced wrong RGBA");
  paint.SetParameter("Color", Float3(0.25f, 0, 0));
  Check(evaluate.Run(*paint.GetGraphInstance()) == Float4(0.25f, 0, 0, 1), "Runtime override did not reach compiled code");
  paint.ResetParameter("Color");
  Check(evaluate.Run(*paint.GetGraphInstance()) == Float4(1, 0, 0, 1), "Parent default was not restored");
  Reject([&] { paint.SetParameter("Opacity", 1.0f); }, "Unknown material parameter");
  Reject([&] { paint.SetParameter("Color", 1.0f); }, "Wrong type");

  materials.LoadShaderNode(assets / "Nodes/Multiply.node.yaml");
  Material graph{.id = "example.materials.red_cpp", .name = "Red from C++",
      .domain = "lighthouse.surface", .shadingType = "lighthouse.unlit",
      .shadingModel = "lighthouse.unlit.standard",
      .parameters = {{"Color", {ValueType::Float3, Float3(1, 0, 0)}}}};
  graph.graph.AddNode("parameter", {"lighthouse.parameter.float3", {{"Value", ParameterReference{"Color"}}}});
  graph.graph.AddNode("constant", {"lighthouse.constant.float3", {}, {{"Value", Float3(1)}}});
  graph.graph.AddNode("multiply", {"example.math.multiply",
      {{"A", NodeOutput{"parameter", "Result"}}, {"B", NodeOutput{"constant", "Result"}}}});
  graph.graph.AddNode("add", {"lighthouse.math.add.float3", {{"A", NodeOutput{"multiply", "Result"}}}});
  graph.graph.outputs["Color"] = NodeOutput{"add", "Result"};
  const CpuEvaluation graphEvaluation(materials.Compile(graph));
  MaterialInstance cppPaint(std::make_shared<const Material>(graph));
  Check(graphEvaluation.Run(cppPaint) == Float4(1, 0, 0, 1), "C++ graph produced wrong RGBA");
  const auto graphRoundTrip = ParseMaterialYaml(YAML::Load(WriteMaterialYaml(graph)));
  Check(materials.Compile(graphRoundTrip).evaluation.source == materials.Compile(graph).evaluation.source,
        "Connected graph changed during YAML round-trip");
  auto removed = graph;
  Check(removed.graph.RemoveNode("add") && !removed.graph.outputs.contains("Color"),
        "Removing a node left a dangling output binding");

  MaterialInstance defaultPaint(std::make_shared<const Material>(removed));
  Check(CpuEvaluation(materials.Compile(removed)).Run(defaultPaint) == Float4(1),
        "Standard model defaults were not evaluated");

  // This model exists only to test independent schemas within the same type.
  ShadingModel alternate{.id = "example.unlit.alternate", .domain = graph.domain,
      .shadingType = graph.shadingType, .inputType = "AlternateInputs", .function = "ShadeAlternate",
      .inputs = {{"Tint", {ValueType::Float3}}},
      .implementation = {"alternate_unlit",
          "public SurfaceUnlitResult ShadeAlternate(AlternateInputs inputs) { "
          "SurfaceUnlitResult result; result.RGBA = float4(inputs.Tint.bgr, 1.0f); return result; }"},
      .convertToUnlit = [](MaterialConversionBuilder&) {},
      .buildDefaultMaterial = [](MaterialBuilder& builder)
      {
        builder.MapOutput("Tint", builder.AddParameter("Tint", Float3(1)));
      }};
  materials.Register(alternate);
  auto alternateGraph = graph;
  alternateGraph.shadingModel = alternate.id;
  Reject([&] { materials.Compile(alternateGraph); }, "Unknown material output 'Color'");
  alternateGraph.graph.outputs.clear();
  Reject([&] { materials.Compile(alternateGraph); }, "Tint: Missing required binding");
  alternateGraph.graph.outputs["Tint"] = NodeOutput{"add", "Result"};
  const auto alternateModule = materials.Compile(alternateGraph);
  Check(alternateModule.shadingModel == alternate.id, "Compilation lost the selected model");
  MaterialInstance alternatePaint(std::make_shared<const Material>(alternateGraph));
  Check(CpuEvaluation(alternateModule).Run(alternatePaint) == Float4(0, 0, 1, 1),
        "Alternate model did not evaluate its own graph output");

  Check(materials.GetUnlitMaterialInstance(paint) == paint, "Unlit material should retain identity");
  auto litGraph = graph;
  litGraph.id = "example.materials.lit_procedural";
  litGraph.shadingType = "lighthouse.lit";
  litGraph.shadingModel = "lighthouse.cook_torrance";
  litGraph.graph.outputs["BaseColor"] = litGraph.graph.outputs.at("Color");
  litGraph.graph.outputs.erase("Color");
  litGraph.graph.outputs["Opacity"] = Value(0.5f);
  auto litDefinition = Lighthouse::MaterialResource::FromGraph(litGraph);
  auto original = litDefinition.Instantiate({{"Color", Float3(0, 1, 0)}});
  auto sibling = litDefinition.Instantiate({{"Color", Float3(0, 0, 1)}});
  auto derived = materials.GetUnlitMaterialInstance(original);
  auto derivedSibling = materials.GetUnlitMaterialInstance(sibling);
  Check(derived == materials.GetUnlitMaterial(original), "Unlit conversion did not reuse the instance");
  Check(derived != derivedSibling && derived.ResolveGraph() == derivedSibling.ResolveGraph(),
        "Instances must share their converted graph and retain independent parameter values");
  Check(derived.ResolveGraph()->graph.Nodes().size() == litGraph.graph.Nodes().size(),
        "Conversion lost the procedural nodes");
  const CpuEvaluation convertedEvaluation(materials.Compile(*derived.ResolveGraph()));
  Check(convertedEvaluation.Run(*derived.GetGraphInstance()) == Float4(0, 1, 0, 0.5f) &&
        convertedEvaluation.Run(*derivedSibling.GetGraphInstance()) == Float4(0, 0, 1, 0.5f),
        "Converted graph lost its procedural color, override, or opacity");
  original.SetParameter("Color", Float3(0.25f, 0, 0));
  Check(derived.GetRevision() == original.GetRevision() &&
        convertedEvaluation.Run(*derived.GetGraphInstance()) == Float4(0.25f, 0, 0, 0.5f),
        "Derived instance did not reflect the source parameter update");
  original.ResetParameter("Color");
  Check(convertedEvaluation.Run(*derived.GetGraphInstance()) == Float4(1, 0, 0, 0.5f),
        "Derived instance did not reflect the source parameter reset");
  Reject([&] { derived.SetParameter("Color", Float3(0)); }, "Edit the source");
  Check(!original.ResolveGraph()->graph.outputs.contains("Color") &&
        materials.Compile(*original.ResolveGraph()).shadingModel == "lighthouse.cook_torrance",
        "Conversion changed the original Lit graph");

  auto helperModel = materials.GetShadingModel(litGraph.shadingModel);
  helperModel.id = "example.lit.with_conversion_node";
  helperModel.convertToUnlit = [](MaterialConversionBuilder& builder)
  {
    builder.AddNode("scale", {"example.math.multiply",
        {{"A", NodeOutput{"add", "Result"}}, {"B", Value(Float3(0.5f))}}});
    builder.SetOutput("Color", NodeOutput{"scale", "Result"});
  };
  materials.Register(helperModel);
  auto helperGraph = litGraph;
  helperGraph.shadingModel = helperModel.id;
  auto helperMaterial = materials.GetUnlitMaterial(Lighthouse::MaterialResource::FromGraph(helperGraph));
  Check(CpuEvaluation(materials.Compile(*helperMaterial.ResolveGraph())).Run(*helperMaterial.GetGraphInstance())
        == Float4(0.5f, 0, 0, 1), "Conversion builder could not add a processing node");

  helperModel.id = "example.lit.invalid_conversion";
  helperModel.convertToUnlit = {};
  Reject([&] { materials.Register(helperModel); }, "requires ConvertToUnlit");
  helperModel.convertToUnlit = [](MaterialConversionBuilder& builder) { builder.MapOutput("Metallic", "Color"); };
  materials.Register(helperModel);
  helperGraph.shadingModel = helperModel.id;
  Reject([&] { materials.GetUnlitMaterial(Lighthouse::MaterialResource::FromGraph(helperGraph)); },
         "Cannot map source output 'Metallic' to Unlit output 'Color' with a different type");

  auto invalid = graph;
  invalid.shadingModel.clear();
  Reject([&] { materials.Compile(invalid); }, "A shading model is required");
  invalid.shadingModel = "example.absent";
  Reject([&] { materials.Compile(invalid); }, "Unknown shading model");
  auto otherType = materials.GetShadingType(graph.shadingType);
  otherType.id = "example.other_type";
  materials.Register(otherType);
  invalid = graph;
  invalid.shadingType = otherType.id;
  Reject([&] { materials.Compile(invalid); }, "requires shading type 'lighthouse.unlit'");
  auto otherDomain = materials.GetDomain(graph.domain);
  otherDomain.id = "example.other_domain";
  materials.Register(otherDomain);
  invalid = graph;
  invalid.domain = otherDomain.id;
  Reject([&] { materials.Compile(invalid); }, "requires domain 'lighthouse.surface'");
  auto invalidModel = alternate;
  invalidModel.id = "example.unlit.invalid";
  invalidModel.domain = otherDomain.id;
  Reject([&] { materials.Register(invalidModel); }, "Incompatible domain for shading model");
  invalidModel.domain = graph.domain;
  invalidModel.inputs.at("Tint").defaultValue = 1.0f;
  Reject([&] { materials.Register(invalidModel); }, "Incompatible default");

  invalid = graph;
  invalid.graph.outputs["Color"] = NodeOutput{"absent", "Result"};
  Reject([&] { materials.Compile(invalid); }, "Unknown graph node");
  invalid.graph.outputs["Color"] = Value(1.0f);
  Reject([&] { materials.Compile(invalid); }, "Expected float3 literal");
  invalid = graph;
  invalid.graph.AddNode("required", {"lighthouse.parameter.float3"});
  Reject([&] { materials.Compile(invalid); }, "Missing required binding");
  invalid = graph;
  invalid.graph.AddNode("cycle", {"example.math.multiply", {{"A", NodeOutput{"cycle", "Result"}}}});
  Reject([&] { materials.Compile(invalid); }, "Dependency cycle");
  invalid = graph;
  materials.Register(ShaderNode{.id = "example.invalid", .outputs = {{"Result", {ValueType::Float}}},
                                .code = "Result = unknown_symbol;"});
  invalid.graph.AddNode("bad_slang", {"example.invalid"});
  Reject([&] { materials.Compile(invalid); }, "unknown_symbol");

  std::cout << "Surface Unlit red evaluated to (1, 0, 0, 1).\n";
  return 0;
}
catch (const std::exception& error)
{
  std::cerr << error.what() << '\n';
  return 1;
}
