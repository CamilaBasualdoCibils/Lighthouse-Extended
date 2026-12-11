#include "Lighthouse/Extended/Core/ApplicationExtended.hpp"
#include "Lighthouse/Extended/Rendering/Feature/Deferred/DeferredRenderFeature.hpp"
#include "Lighthouse/Extended/Rendering/Feature/Scene/BasicSceneProvider.hpp"
#include "Lighthouse/Extended/Rendering/Renderer.hpp"
#include "Lighthouse/Extended/Resources/Resource.hpp"
#include "Lighthouse/Extended/World/Entity/CameraComponent.hpp"
#include "Lighthouse/Extended/World/Entity/Transform.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <vector>
using namespace Lighthouse;
class LitSceneExample : IApplicationExtended
{

protected:
  void OnStartExtended() override
  {
    auto windowView = GetRenderer().CreateWindowView();
    auto& view = GetRenderer().CreateView(windowView);
    auto scene =
        Resource::LoadScene(
            "/home/camila/Downloads/Sponza/main_sponza/"
            "NewSponza_Main_glTF_003.gltf",
            SceneLoadOptions{.textureOptions =
                                 TextureLoadOptions{.maxResolution = 256}})
            .GetDefaultScene();
    GetRenderer().SetSceneProvider(std::make_shared<BasicSceneProvider>(scene));
    view.SetRenderFeature<Lighthouse::DeferredRenderFeature>();
    auto cameraEntity = scene.CreateEntity("Camera");
    cameraEntity.Add<CameraComponent>();
    cameraEntity.Add<Transform>().SetPos({0, 1.8f, 0});
    GetRenderer().BindCamera(cameraEntity, view);
  }

public:
  void OnUpdateExtended(float deltaTime) override {

    
  }
};

int main()
{

  return 0;
}