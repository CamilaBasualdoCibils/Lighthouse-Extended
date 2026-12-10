# Rendering

Extended's `Renderer` owns graph output views. A view holds a render feature and
a view family. The feature builds its passes into Engine's render graph and
returns the color outputs it produced for the family. The composer controls
graph compilation and execution.

```cpp
auto provider = std::make_shared<Lighthouse::SceneProvider>(device);
provider->AddProvider<Lighthouse::SceneMeshView>();
provider->SetScene(scene);

auto rendererHandle = composer.AddTechnique<Lighthouse::Renderer>();
auto& renderer = *composer.GetTechnique(rendererHandle);
auto& view = renderer.CreateGraphOutputView();
view.SetViewFamily({{Lighthouse::RenderViewData{.id = 1, .resolution = {640, 480}}}});
view.SetRenderFeature<Lighthouse::UnlitRenderFeature>(provider, materials);
```

For wireframe, configure `SceneMeshView` with wire indices enabled and select
`WireframeRenderFeature`. Output views can share a scene provider.

## Material module composition

Each material selects its domain, shading type, and shading model explicitly.

```yaml
domain: lighthouse.surface
shadingType: lighthouse.unlit
shadingModel: lighthouse.unlit.standard
```

The shading type defines the shading result contract. The selected model defines
the graph's output pins by name, type, and optional default. Compilation checks
that the model belongs to the specified type and domain. Surface Unlit Standard
exposes `Color` (linear RGB, white by default) and `Opacity` (1 by default).

`MaterialSystem::Compile` produces an importable Slang evaluation module and
its dependencies, including the selected model. The feature supplies its own
Slang source, bindings, entry points, and pipeline state. It passes its private
source and material dependencies to `Extended::CompileSlang`.

```cpp
auto module = materials.Compile(*material.ResolveGraph());
auto dependencies = module.dependencies;
dependencies.push_back(module.evaluation);

Lighthouse::Extended::SlangSource featureShader{
    "my_feature", BuildMyFeatureSource(module.evaluation.name)};
auto fragment = Lighthouse::Extended::CompileSlang(
    featureShader, Lighthouse::ShaderStage::Fragment, "MyFragment", dependencies);
```

The feature's source imports the generated module by name. Its entry points
provide the evaluation context and parameter values to `EvaluateMaterial`.
It evaluates the graph, calls the selected model, and returns the shading
type's result. For example, the Unlit feature owns its scene bindings and
consumes a Surface Unlit result. Wireframe owns a separate shader and draws mesh edges.

View families can supply live matrices through a view source. Changes to view
identity, resolution, or feature configuration require graph recompilation.

## Texture resources

Materials can hold named texture handles. `Resource::LoadTexture(path)` creates
a file reference. `Resource::LoadEmbeddedTexture(gltfPath, imageIndex)` creates
a reference to an image embedded in a glTF file. Both defer image decoding until
resolution. Scene imports keep the parsed glTF asset available to embedded
references. Material instances retain their parent's texture handles.

Unlit resolves the material's `baseColor` texture when it builds its passes and
shares the GPU image and sampler across draws using that handle. Mesh views
provide geometry, transform buffers, and material handles.

## Scene material importing

`Scene::LoadScene(path, options)` creates the default world scene.
`Resource::LoadScene(path, options)` returns a scene resource with access to
all scenes and the shared resource catalog.

```cpp
auto paint = Lighthouse::Resource::LoadMaterial("Materials/Paint.material.yaml");
Lighthouse::SceneLoadOptions options;
options.materialImporter = [&](const Lighthouse::ImportedMaterialDescription& material)
{
  return paint->Instantiate();
};
auto scene = Lighthouse::Scene::LoadScene("scene.glb", options);
```

`Resource::LoadMaterial` reads the YAML lazily, when the material is first
resolved. The scene importer runs synchronously once for each declared material
during a load or reload. Returned handles are shared by primitives referencing
that material. A reload uses the options supplied to that call. Unassigned
primitives share a white material.

The glTF description uses source shading model IDs and named properties such
as `baseColorFactor`, `alphaMode`, and `doubleSided`. Extension payloads retain
their original names and nested values under `extensions`. Texture entries
such as `baseColor` provide lazy handles, sampler settings, and UV coordinates.
A custom importer can pass the texture and coordinates to
`MaterialResource::SetTexture` when constructing its instance.

The default importer uses Surface Unlit Standard. It warns when approximating
other shading models with an Unlit preview or skipping source settings such as
alpha masking and blending. Required glTF extensions outside the parser's
supported set remain load errors.
