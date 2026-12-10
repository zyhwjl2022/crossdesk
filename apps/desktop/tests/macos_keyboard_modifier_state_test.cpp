#include "macos_keyboard_modifier_state.h"

#include <cstdint>
#include <iostream>

namespace {

bool ExpectEqual(const char* name, uint32_t actual, uint32_t expected) {
  if (actual == expected) {
    return true;
  }

  std::cerr << name << " mismatch\n"
            << "  expected: " << expected << "\n"
            << "  actual:   " << actual << "\n";
  return false;
}

}  // namespace

int main() {
  crossdesk::MacKeyboardModifierState state;

  bool ok = true;
  ok &= ExpectEqual("initial flags", state.flags(), 0);
  ok &= ExpectEqual("left shift down", state.Update(0xA0, true),
                    crossdesk::kMacInjectedModifierShift);
  ok &= ExpectEqual("shifted semicolon keeps shift", state.Update(0xBA, true),
                    crossdesk::kMacInjectedModifierShift);
  ok &= ExpectEqual("semicolon up keeps shift", state.Update(0xBA, false),
                    crossdesk::kMacInjectedModifierShift);
  ok &=
      ExpectEqual("right shift down while left held", state.Update(0xA1, true),
                  crossdesk::kMacInjectedModifierShift);
  ok &= ExpectEqual("left shift up while right held", state.Update(0xA0, false),
                    crossdesk::kMacInjectedModifierShift);
  ok &=
      ExpectEqual("right shift up clears shift", state.Update(0xA1, false), 0);

  ok &= ExpectEqual("left control down", state.Update(0xA2, true),
                    crossdesk::kMacInjectedModifierControl);
  ok &= ExpectEqual("right alt adds option", state.Update(0xA5, true),
                    crossdesk::kMacInjectedModifierControl |
                        crossdesk::kMacInjectedModifierOption);
  ok &= ExpectEqual("left command adds command", state.Update(0x5B, true),
                    crossdesk::kMacInjectedModifierControl |
                        crossdesk::kMacInjectedModifierOption |
                        crossdesk::kMacInjectedModifierCommand);
  ok &= ExpectEqual("left control up leaves option command",
                    state.Update(0xA2, false),
                    crossdesk::kMacInjectedModifierOption |
                        crossdesk::kMacInjectedModifierCommand);
  ok &= ExpectEqual("right alt up leaves command", state.Update(0xA5, false),
                    crossdesk::kMacInjectedModifierCommand);
  ok &= ExpectEqual("left command up clears all", state.Update(0x5B, false), 0);

  // Device-dependent side bits must follow the same left/right state so posted
  // modifier events look like hardware to consumers that resolve the side.
  ok &= ExpectEqual("no device bits initially", state.device_flags(), 0);
  ok &= ExpectEqual("left shift device bit", state.Update(0xA0, true),
                    crossdesk::kMacInjectedModifierShift);
  ok &= ExpectEqual("left shift device bits", state.device_flags(),
                    crossdesk::kMacDeviceLeftShift);
  ok &= ExpectEqual("right shift adds right bit", state.Update(0xA1, true),
                    crossdesk::kMacInjectedModifierShift);
  ok &= ExpectEqual("both shift device bits", state.device_flags(),
                    crossdesk::kMacDeviceLeftShift |
                        crossdesk::kMacDeviceRightShift);
  state.Update(0xA0, false);
  state.Update(0xA1, false);
  ok &= ExpectEqual("shift device bits cleared", state.device_flags(), 0);

  ok &= ExpectEqual("right option device bits", state.Update(0xA5, true),
                    crossdesk::kMacInjectedModifierOption);
  ok &= ExpectEqual("right option device flag", state.device_flags(),
                    crossdesk::kMacDeviceRightOption);
  ok &= ExpectEqual("left command beside right option",
                    state.Update(0x5B, true),
                    crossdesk::kMacInjectedModifierOption |
                        crossdesk::kMacInjectedModifierCommand);
  ok &= ExpectEqual("option+command device flags", state.device_flags(),
                    crossdesk::kMacDeviceRightOption |
                        crossdesk::kMacDeviceLeftCommand);
  state.Update(0xA5, false);
  state.Update(0x5B, false);

  ok &= ExpectEqual("generic control maps to left", state.Update(0x11, true),
                    crossdesk::kMacInjectedModifierControl);
  ok &= ExpectEqual("generic control device flag", state.device_flags(),
                    crossdesk::kMacDeviceLeftControl);
  ok &= ExpectEqual("right control device flag", state.Update(0xA3, true),
                    crossdesk::kMacInjectedModifierControl);
  ok &= ExpectEqual("both control device flags", state.device_flags(),
                    crossdesk::kMacDeviceLeftControl |
                        crossdesk::kMacDeviceRightControl);
  state.Update(0x11, false);
  state.Update(0xA3, false);
  ok &= ExpectEqual("control device flags cleared", state.device_flags(), 0);

  return ok ? 0 : 1;
}
