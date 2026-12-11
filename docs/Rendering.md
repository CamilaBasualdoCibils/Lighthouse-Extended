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

The default importer creates Cook–Torrance instances from the available base
color, metallic, and roughness factors. Its default graph samples base color and the packed metallic–roughness texture
and applies the imported factors. Metallic reads blue and roughness reads green.
Unlit conversion retains the albedo and opacity graph. The importer warns about
unsupported fields such as alpha masking, normal maps, and emissive settings. Required glTF extensions outside the
parser's supported set remain load errors.

Each Surface shading model registers its own Unlit conversion. The Unlit
feature requests the derived material when building its draws. The derived
material uses the original graph's nodes, reads the source's live parameters,
and shares its texture bindings. Instances of the same source graph share a
derived graph. The source material remains assigned to the entity. The
XRRenderFeatures example uses the default importer and this conversion path.

## Forward rendering

Forward draws opaque Surface Lit objects individually from the existing mesh
view into a color and depth target. It interpolates vertex normals when supplied
and uses triangle normals for geometry without them. It sums direct lighting from up to 256 enabled directional, point, and spot lights.

```cpp
auto provider = std::make_shared<Lighthouse::SceneProvider>(device);
provider->AddProvider<Lighthouse::SceneMeshView>();
provider->AddProvider<Lighthouse::SceneLightView>();
provider->SetScene(scene);
view.SetRenderFeature<Lighthouse::ForwardRenderFeature>(provider);
```

Assign a Lit material instance to each object's `MeshRender`. Set a
`Light` component's color and intensity, and use its entity's `Transform`
for position and direction. An unrotated light emits along local −Z. `SceneLightView` packs and uploads the
lights. Forward reads its buffer through the render graph.

```yaml
version: 1
id: example.matte
name: Matte
domain: lighthouse.surface
shadingType: lighthouse.lit
shadingModel: lighthouse.lambert
outputs:
  Color:
    value: [0.7, 0.2, 0.1]
```

| Shading model | Graph outputs |
| --- | --- |
| `lighthouse.lambert` | `Color` |
| `lighthouse.phong` | `DiffuseColor`, `SpecularColor`, `Shininess` |
| `lighthouse.cook_torrance` | `BaseColor`, `Metallic`, `Roughness` |

A Surface Lit model exports `EvaluateLight` to evaluate its material result
for one normal, view direction, and light direction. Forward supplies those
directions through its own shader and handles light intensity and attenuation.
The feature draws Surface Lit graph materials. Transparency and shadows are
outside this pass. Call
`SceneProvider::SetScene` when changing the light snapshot.

Run `LighthouseExtendedMaterialsExample` to open the Forward sphere scene.
The columns show Lambert, Phong, and Cook–Torrance, with two distinct materials
per column. The headless material validation remains a separate test target.

## Texture resolution during loading

```cpp
Lighthouse::SceneLoadOptions options;
options.textureOptions = Lighthouse::TextureLoadOptions{
    .resolutionDivisor = 2,
    .minResolution = 128,
    .maxResolution = 2048};
auto scene = Lighthouse::Scene::LoadScene("scene.glb", options);
```

The options apply to file and embedded textures when their pixels are resolved.
An explicit target overrides the divisor. With aspect preservation enabled, the
original image fits inside the target rectangle before the longest side is
clamped. A minimum can upscale a texture. The default resize filters are Box
for downscaling and Cubic for upscaling. Sampler settings remain independent.

In Engine, `Assets::LoadTexture` loads a standalone texture. Pass
`GLTFLoadOptions::textureOptions` to `Assets::ParseGLTF` and resolve a texture
index with `Assets::LoadGLTFTexture`. For textures used as both color and data,
the direct resolver accepts an explicit color space. Scene material bindings
already select the color space for their slot. If the base resolution changes,
mipmaps are regenerated from the resized image unless the resource requests
`MipPolicy::None`.

## Default materials and texture fallbacks

```cpp
auto material = materials.CreateMaterial("lighthouse.phong", "example.custom");
auto instance = materials.CreateMaterialInstance("lighthouse.cook_torrance");
instance.SetTexture("baseColor", Lighthouse::Resource::LoadTexture("paint.png"));
instance.RemoveTexture("baseColor");
```

Each shading model supplies a cached default graph. Custom graphs can declare
a `texture2D` parameter with a numeric RGBA fallback and read it through an
explicit `lighthouse.texture.sample2d` node.

```yaml
parameters:
  baseColor:
    type: texture2D
    fallback: [1.0, 1.0, 1.0, 1.0]
nodes:
  albedo:
    type: lighthouse.texture.sample2d
    texture: baseColor
```

A sample node produces a `float4` result. Texture assignment updates the
descriptor while preserving the compiled graph. Graph texture bindings use
UV sets 0 and 1, including each binding's scale, rotation, and offset.

## Vulkan bindless materials

The Extended renderer currently requires Vulkan with descriptor indexing.
Engine OpenGL applications remain supported. The Extended OpenGL bindless
implementation is pending native-driver verification.

Forward and Unlit share a device-scoped texture resolver, bindless texture
table, and GPU material parameter storage. Draws carry material offsets rather
than texture descriptor sets. A page/view uses a single pass binding for
the camera, scene buffers, and material offsets. Texture descriptors are
registered by the resolver and shared across the features and eyes.

The resolver's upload pass records resource copies and transitions. Rendering
skips material draws while their futures are pending. A material update
publishes a new parameter allocation after its upload retires. The compiled
graph and existing pipeline stay valid.
