#include <Lighthouse/Extended/Rendering/RenderViewFamily.hpp>
#include <gtest/gtest.h>

using namespace Lighthouse;

TEST(RenderFeatures, InvalidViewFamiliesAreRejected)
{
  const RenderViewData view{.id = 1, .resolution = {64, 64}};
  const RenderViewFamily duplicate{{view, view}};
  EXPECT_THROW(duplicate.Validate(), std::invalid_argument);

  auto invalid = RenderViewFamily{{view}};
  invalid.views.front().id = 0;
  EXPECT_THROW(invalid.Validate(), std::invalid_argument);
  invalid.views.front() = view;
  invalid.views.front().resolution.x = 0;
  EXPECT_THROW(invalid.Validate(), std::invalid_argument);
}
