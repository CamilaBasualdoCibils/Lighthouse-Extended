#include <Lighthouse/Extended/World/Entity/CameraComponent.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Scene/BasicSceneProvider.hpp>
#include <Lighthouse/Backends/IO/GLFW/GLFWBackend.hpp>
#include <Lighthouse/Engine/Engine.hpp>
#include <Lighthouse/Extended/Core/ApplicationExtended.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Forward/ForwardRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/World/Entity/Light.hpp>
#include <Lighthouse/Extended/Resources/Resource.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>

#ifdef LIGHTHOUSE_FORWARD_EXAMPLE_OPENGL
#include <Lighthouse/Backends/Render/OpenGL/OpenGLBackend.hpp>
#endif
#ifdef LIGHTHOUSE_FORWARD_EXAMPLE_VULKAN
#include <Lighthouse/Backends/Render/Vulkan/VulkanBackend.hpp>
#endif

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

namespace
{
using namespace Lighthouse;

std::filesystem::path assetPath;

Scene MakeScene()
{
  auto scene = Scene::LoadScene(assetPath);
  const auto addLight = [&](const char* name, Vec3 rotation, Vec3 color, float intensity)
  {
    auto entity = scene.CreateEntity(name);
    entity.Add<Transform>().SetRotEuler(rotation);
    auto& light = entity.Add<Light>();
    light.color = color;
    light.intensity = intensity;
  };
  addLight("Key", {-.32f, -.32f, 0}, {1.0f, .94f, .86f}, 3.0f);
  addLight("Fill", {.32f, .70f, 0}, {.72f, .83f, 1.0f}, 1.6f);
  addLight("Rim", {-.25f, 2.24f, 0}, {.8f, .88f, 1.0f}, 2.0f);
  return scene;
}

void PositionCamera(Entity& camera, std::uint32_t width, std::uint32_t height)
{
  const auto aspect = float(width) / float(height);
  const Vec3 eye{.45f, .20f, std::max(4.7f, 4.7f / aspect)};
  camera.Get<Transform>().SetMatrix(glm::inverse(glm::lookAtRH(eye, Vec3(0), Vec3(0, 1, 0))));
  camera.Get<CameraComponent>().projection = CameraAsset::Perspective{
      .yfov = glm::radians(31.0f), .zfar = eye.z + 20.0f, .znear = .1f};
}

class ForwardRenderFeatureExample final : public IApplicationExtended
{
public:
  void OnStartExtended() override
  {
    auto& composer = GetRenderer();
    const auto handle = composer.CreateWindowView({
        .title = "Forward Render Feature | Damaged Helmet",
        .width = 1200, .height = 780});
    m_window = composer.GetView<WindowView>(handle);
    const auto size = m_window->GetWindow()->GetFramebufferSize();
    m_resolution = {std::max(size.width, 1u), std::max(size.height, 1u)};

    auto scene = MakeScene();
    m_camera = scene.CreateEntity("Window camera");
    m_camera.Add<Transform>();
    m_camera.Add<CameraComponent>();
    PositionCamera(m_camera, m_resolution.x, m_resolution.y);
    GetRenderer().SetSceneProvider(std::make_shared<BasicSceneProvider>(std::move(scene)));
    auto& view = GetRenderer().CreateView(handle);
    view.SetRenderFeature<ForwardRenderFeature>();
    GetRenderer().BindCamera(m_camera, view);

    composer.Compile();
  }

  void OnUpdateExtended(float) override
  {
    const auto size = m_window->GetWindow()->GetFramebufferSize();
    if (size.width == 0 || size.height == 0)
      return;
    if (m_resolution != UVec2(size.width, size.height))
    {
      m_resolution = {size.width, size.height};
      PositionCamera(m_camera, m_resolution.x, m_resolution.y);
    }
    GetRenderer().Render();
  }

private:
  Entity m_camera;
  WindowView* m_window{};
  UVec2 m_resolution{};
};
} // namespace

int main(int argc, char** argv)
{
  if (argc > 2)
  {
    std::cerr << "Usage: ForwardRenderFeatureExample [model.gltf|model.glb]\n";
    return 2;
  }
  assetPath = argc == 2 ? std::filesystem::path(argv[1])
                       : std::filesystem::path(LIGHTHOUSE_FORWARD_EXAMPLE_ASSETS) / "DamagedHelmet.gltf";
  Lighthouse::Config config{.name = "Forward Render Feature Example",
      .graphics = {.selection = Lighthouse::BackendSelection::FirstAvailable}};
  config.AddIOBackend<Lighthouse::GLFWBackend>();
  config.graphics.requirements.Require(Lighthouse::GraphicsFeature::BindlessResources);
#ifdef LIGHTHOUSE_FORWARD_EXAMPLE_VULKAN
  config.AddRenderBackend<Lighthouse::VulkanBackend>();
#endif
  if (config.graphics.backends.empty())
  {
    std::cerr << "This Lighthouse Extended example requires a build with Vulkan bindless rendering.\n";
    return 2;
  }
  return Lighthouse::Run<ForwardRenderFeatureExample>(config);
}
