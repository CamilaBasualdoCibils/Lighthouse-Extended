#pragma once

namespace Lighthouse
{
enum class XRHand { Left, Right };
enum class XRPoseType { Grip, Aim };

struct XRControllerComponent
{
  XRHand hand = XRHand::Left;
  XRPoseType poseType = XRPoseType::Grip;
};
}
