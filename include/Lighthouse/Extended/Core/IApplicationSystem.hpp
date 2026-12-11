#pragma once

namespace Lighthouse
{
class IApplicationExtended;

class IApplicationSystem
{
public:
  virtual ~IApplicationSystem() = default;
  virtual void Initialize(IApplicationExtended&) {}
  virtual void Update(float deltaTime) = 0;
  virtual void Shutdown() noexcept {}
};
}
