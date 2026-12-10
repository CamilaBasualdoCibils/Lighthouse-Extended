#include <Lighthouse/Extended/Rendering/Shaders/SlangCompiler.hpp>

#include <cstring>
#include <slang.h>
#include <slang-com-ptr.h>
#include <stdexcept>

namespace Lighthouse::Extended
{
namespace
{
std::string Diagnostics(slang::IBlob* blob)
{
  if (!blob || !blob->getBufferSize())
    return {};
  const auto* text = static_cast<const char*>(blob->getBufferPointer());
  const auto size = blob->getBufferSize();
  return std::string(text, size - (text[size - 1] == '\0'));
}

class Compilation
{
public:
  explicit Compilation(const char* profile = nullptr)
  {
    if (SLANG_FAILED(slang::createGlobalSession(global.writeRef())))
      throw std::runtime_error("Cannot initialize Slang");
    slang::SessionDesc description;
    description.defaultMatrixLayoutMode = SLANG_MATRIX_LAYOUT_COLUMN_MAJOR;
    slang::TargetDesc target;
    slang::CompilerOptionEntry entryName{
        slang::CompilerOptionName::VulkanUseEntryPointName,
        {slang::CompilerOptionValueKind::Int, 1}};
    if (profile)
    {
      target.format = SLANG_SPIRV;
      target.profile = global->findProfile(profile);
      target.compilerOptionEntries = &entryName;
      target.compilerOptionEntryCount = 1;
      description.targets = &target;
      description.targetCount = 1;
    }
    if (SLANG_FAILED(global->createSession(description, session.writeRef())))
      throw std::runtime_error("Cannot create Slang session");
  }

  slang::IModule* Load(const SlangSource& source)
  {
    const auto path = source.name + ".slang";
    auto* module = session->loadModuleFromSourceString(
        source.name.c_str(), path.c_str(), source.source.c_str(), diagnostics.writeRef());
    const auto message = Diagnostics(diagnostics);
    if (!module)
      throw std::runtime_error("Slang module '" + source.name + "':\n" + message);
    warnings += message;
    return module;
  }

  Slang::ComPtr<slang::IGlobalSession> global;
  Slang::ComPtr<slang::ISession> session;
  Slang::ComPtr<slang::IBlob> diagnostics;
  std::string warnings;
};
}

std::string ValidateSlang(std::span<const SlangSource> dependencies,
                          const SlangSource& source)
{
  Compilation compilation;
  for (const auto& dependency : dependencies)
    compilation.Load(dependency);
  compilation.Load(source);
  return compilation.warnings;
}

Lighthouse::Shader CompileSlang(const SlangSource& source,
                               Lighthouse::ShaderStage stage,
                               std::string_view entryPoint,
                               std::span<const SlangSource> dependencies)
{
  Compilation compilation("spirv_1_3");
  for (const auto& dependency : dependencies)
    compilation.Load(dependency);
  auto* module = compilation.Load(source);
  const std::string name(entryPoint);
  Slang::ComPtr<slang::IEntryPoint> entry;
  if (SLANG_FAILED(module->findEntryPointByName(name.c_str(), entry.writeRef())))
    throw std::runtime_error("Missing Slang entry '" + name + "' in " + source.name);

  slang::IComponentType* components[] = {module, entry.get()};
  Slang::ComPtr<slang::IComponentType> program, linked;
  Slang::ComPtr<slang::IBlob> binary;
  auto& diagnostics = compilation.diagnostics;
  if (SLANG_FAILED(compilation.session->createCompositeComponentType(
          components, 2, program.writeRef(), diagnostics.writeRef())) ||
      SLANG_FAILED(program->link(linked.writeRef(), diagnostics.writeRef())) ||
      SLANG_FAILED(linked->getEntryPointCode(0, 0, binary.writeRef(), diagnostics.writeRef())))
    throw std::runtime_error("Cannot compile Slang entry '" + name + "':\n" +
                             Diagnostics(diagnostics));

  const auto size = binary ? binary->getBufferSize() : 0;
  if (size < sizeof(std::uint32_t) || size % sizeof(std::uint32_t))
    throw std::runtime_error("Slang returned invalid SPIR-V for entry '" + name + "'");
  std::vector<std::uint32_t> words(size / sizeof(std::uint32_t));
  std::memcpy(words.data(), binary->getBufferPointer(), size);
  return Lighthouse::Shader(stage, name, std::move(words));
}
}
