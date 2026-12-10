# Lighthouse-Extended

Reusable scenes, entities, transforms, cameras, graph materials, and scene rendering. CPU assets, mesh/image data and glTF loading come from Engine. Public types use namespace `Lighthouse`.

## Build and consume

Clone recursively. Configure with the `vcpkg-preset` preset, then build and run CTest. The repository manifest declares dependencies for Extended and its nested Engine dependency; its overlay configuration includes Engine's patched ImGui port.

```sh
cmake --preset vcpkg-preset -DLIGHTHOUSE_EXTENDED_BUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

An unrelated application can use:

```cmake
add_subdirectory(extern/Lighthouse-Extended)
target_link_libraries(MyApplication PRIVATE Lighthouse::Extended)
```

Engine is initialized automatically unless `Lighthouse::Engine` already exists. `LIGHTHOUSE_EXTENDED_BUILD_TESTING` controls Extended's tests; `BUILD_TESTING` controls Engine's tests. Existing backend and ImGui selection options remain available. The GPU material tests run on each enabled render backend. Scene and asset tests can run without a render backend.

Include `<Lighthouse/Extended/World/Scene.hpp>` for entities and scenes, and `<Lighthouse/Extended/Rendering/Renderer.hpp>` for the provided scene renderer. A Scene does not require constructing a Renderer.

## Rendering and materials

Configure each graph output view with a render feature and a view family.
Unlit supports Surface Unlit material graphs. Wireframe draws scene mesh
edges with its own shader.

Load a graph material as a lazy resource, instantiate it with runtime
parameters, and assign the resulting handle to `MeshRender`.

```cpp
auto red = materials.LoadMaterial(assets / "Materials/Red.material.yaml");
auto paint = red->Instantiate({{"Color", Lighthouse::Vec3{1, 0, 0}}});
entity.Add<Lighthouse::MeshRender>(meshHandle, paint);
```

See [renderer and material composition](docs/Rendering.md) and the
[Materials example](Examples/Materials).

## Embedded resources

Colocated Slang sources and files under `res/` are embedded into
`Lighthouse::ExtendedEmbedded`. The installed application can use the
embedded resource table to compose its shader modules.

## Pending Git registration

This repository was initially empty. No commits or pushes have been made. Its Engine gitlink records the preserved `b9fddd28c5584bac0142ec705b0e09a5d44e7b10` revision and the migration changes remain uncommitted in Engine.

EESG cannot record an Extended gitlink until Extended has its first commit. Publishing reproducible recursive clones will require authorized Engine changes, an Extended commit recording that new Engine revision, and an EESG commit recording Extended. None is created by this migration.
