#pragma once

#include <array>
#include <cstdint>
#include <cstring>

#include <lvgl.h>

#include "images/WarningSign.h"
#include "temperature/TemperatureDisplay.h"

// The screens of the display as LVGL widgets, built once at start-up. No
// hardware or station code in here (only LVGL, the generated fonts and image,
// and TemperatureDisplay), so a PC simulator can build the same file.
//
// Rules the screens are built by (the display work must stay small and
// bounded, see the PWM-off window notes in MeasurementLoop.h):
//   - no widget is created or deleted at run time, no scrolling, no animation;
//   - text is set only when it changed (lv_label_set_text() redraws the label
//     even for equal text), so a redraw covers just the changed widgets;
//   - switching the screen is the only full-screen redraw.
//
// The Main screen: setpoint row on top, tip temperature row below. The rows'
// layout: each row's visual bounding box is 54 px tall - not the raw 48 px of
// the digits, since the 'C' of the degree-C suffix is bottom-aligned with them
// and sticks up 6 px above the digit top. Centering two such rows with equal
// top margin/gap/bottom margin across the 240 px height solves
// 3*M + 2*54 = 240, giving M = 44: margin 44, row top at y=50 (44+6, since the
// row's own visual top is y-6), row bottom at 98, another 44 px gap, second row
// top at y=148, bottom at 196, then a final 44 px margin to the bottom edge.
//
// The Fault screen, top to bottom:
//   y   4..30   the fault message, red
//   y  46..140  the warning sign (images/WarningSign.h, generated from
//               assets/warning_sign.svg)
//   y 152..206  the live tip temperature (centered), so the user can watch
//               the tip cool down before acknowledging
//   y 220..236  "Press knob to reset" hint
class Ui
{
public:
  static constexpr int32_t WIDTH = 320;
  static constexpr int32_t HEIGHT = 240;

  static constexpr int32_t SETPOINT_Y = 50;
  static constexpr int32_t TIP_Y = 148;
  // 6 px below the sign, since the 'C' sticks up 6 px above the digits.
  static constexpr int32_t FAULT_TIP_Y = 158;

  static constexpr uint32_t SETPOINT_COLOR = 0x00FF00;
  static constexpr uint32_t TIP_COLOR = 0xFF00FF;
  static constexpr uint32_t FAULT_TIP_COLOR = 0xFFFFFF;

  // The temperature displays belong to the caller (the display tasks update
  // them); this builds their widgets onto the screens.
  Ui(TemperatureDisplay &setpoint_, TemperatureDisplay &tip_, TemperatureDisplay &faultTip_)
      : setpoint(setpoint_), tip(tip_), faultTip(faultTip_)
  {
  }

  // Once, after lv_init() and the display exist. Leaves the Main screen showing.
  void build()
  {
    mainScreen = createScreen();
    setpoint.begin(mainScreen);
    tip.begin(mainScreen);

    faultScreen = createScreen();
    messageLabel = lv_label_create(faultScreen);
    lv_obj_set_style_text_color(messageLabel, lv_color_hex(0xFF0000), 0);
    lv_obj_set_style_text_align(messageLabel, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(messageLabel, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_width(messageLabel, WIDTH - 2 * SIDE_MARGIN);
    lv_obj_set_pos(messageLabel, SIDE_MARGIN, MESSAGE_Y);

    lv_obj_t *sign = lv_image_create(faultScreen);
    lv_image_set_src(sign, &WarningSign::IMAGE);
    lv_obj_set_pos(sign, (WIDTH - WarningSign::WIDTH) / 2, SIGN_Y);

    lv_obj_t *hint = lv_label_create(faultScreen);
    lv_obj_set_style_text_font(hint, &font_text_16, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0xD3D3D3), 0);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(hint, WIDTH);
    lv_obj_set_pos(hint, 0, HINT_Y);
    lv_label_set_text_static(hint, "Press knob to reset");

    faultTip.begin(faultScreen);

    lv_screen_load(mainScreen);
  }

  void showMain() { lv_screen_load(mainScreen); }

  // message: ASCII, up to MAX_MESSAGE characters (longer is cut). Font4 (26
  // px) normally; Font2 (16 px) for a message too long to fit the screen
  // width in the big one.
  void showFault(const char *message)
  {
    if (std::strncmp(shownMessage.data(), message, shownMessage.size()) != 0)
    {
      std::strncpy(shownMessage.data(), message, shownMessage.size() - 1);
      shownMessage.back() = '\0';
      const lv_font_t *font =
          (textWidth(&font_text_26, shownMessage.data()) > WIDTH - 2 * SIDE_MARGIN) ? &font_text_16 : &font_text_26;
      lv_obj_set_style_text_font(messageLabel, font, 0);
      lv_label_set_text(messageLabel, shownMessage.data());
    }
    lv_screen_load(faultScreen);
  }

  static constexpr size_t MAX_MESSAGE = 63;

private:
  static constexpr int32_t SIDE_MARGIN = 4;
  static constexpr int32_t MESSAGE_Y = 4;
  static constexpr int32_t SIGN_Y = 46;
  static constexpr int32_t HINT_Y = 220;

  static lv_obj_t *createScreen()
  {
    lv_obj_t *screen = lv_obj_create(nullptr);
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(screen, false);
    return screen;
  }

  static int32_t textWidth(const lv_font_t *font, const char *text)
  {
    int32_t width = 0;
    for (; *text != '\0'; ++text)
    {
      width += static_cast<int32_t>(lv_font_get_glyph_width(font, static_cast<uint32_t>(*text), 0));
    }
    return width;
  }

  TemperatureDisplay &setpoint;
  TemperatureDisplay &tip;
  TemperatureDisplay &faultTip;
  lv_obj_t *mainScreen = nullptr;
  lv_obj_t *faultScreen = nullptr;
  lv_obj_t *messageLabel = nullptr;
  std::array<char, MAX_MESSAGE + 1> shownMessage{};
};
