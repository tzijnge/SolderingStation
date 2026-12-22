#pragma once

#include <cstdint>

#include <lvgl.h>

// A temperature number with its degree-C suffix, as LVGL widgets on one
// screen: the number (a right-aligned label in a fixed-width box, so digits
// grow leftward and the suffix never moves), a ring (the degree mark) and a
// "C" label. Updated through onTemperatureChanged() / showOff(); the text is
// only set when it really changed, since lv_label_set_text() redraws the
// label even for equal text.
//
// Used for the setpoint and the tip temperature on the Main screen and the
// tip temperature on the Fault screen (see Ui). The widgets are created
// once by begin(), after LVGL is up; nothing is created or deleted at run
// time.
//
// Not tip-specific despite the sizing being originally tuned for it - this
// is reused for both the measured tip temperature and the user-set
// temperature setpoint (see main.cpp), which is why the class and its
// methods are named generically rather than "Tip...".
//
// The fonts are generated from the LovyanGFX fonts the display used before
// (see tools/lvgl_fonts.py): font_temperature has the 7-segment digits and
// '-' of Font7 (48 px) and the 'C' of DejaVu72, bottom-aligned with them -
// it sticks up 6 px above the digits, so the label's top is 6 px above y.
class TemperatureDisplay
{
public:
  // Width of the box the number is right-aligned in.
  static constexpr int32_t NUMBER_WIDTH = 110;

  // Left: at the fixed left margin (the Main screen's two rows line up).
  // Center: the whole number + degree-C block centered on the screen (the
  // Fault screen).
  enum class Alignment : uint8_t
  {
    Left,
    Center
  };

  // y: top of the digits. color: 0xRRGGBB.
  constexpr TemperatureDisplay(int32_t y_, uint32_t color_, Alignment alignment_ = Alignment::Left)
      : y(y_), color(color_), alignment(alignment_)
  {
  }

  // Creates the widgets on parent (a screen of WIDTH pixels).
  void begin(lv_obj_t *parent)
  {
    const int32_t left = (alignment == Alignment::Center) ? (SCREEN_WIDTH - TOTAL_WIDTH) / 2 : LEFT_MARGIN;
    const lv_color_t lvColor = lv_color_hex(color);

    number = lv_label_create(parent);
    lv_obj_set_style_text_font(number, &font_temperature, 0);
    lv_obj_set_style_text_color(number, lvColor, 0);
    lv_obj_set_style_text_align(number, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(number, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_width(number, NUMBER_WIDTH);
    lv_obj_set_pos(number, left, y - C_ABOVE_DIGITS);
    lv_label_set_text_static(number, "");

    // The degree mark: a ring, 12 px across, 3 px thick.
    ring = lv_obj_create(parent);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, 2 * DEGREE_RADIUS, 2 * DEGREE_RADIUS);
    lv_obj_set_pos(ring, left + NUMBER_WIDTH + 10, y + 4);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ring, 3, 0);
    lv_obj_set_style_border_color(ring, lvColor, 0);
    lv_obj_set_style_border_opa(ring, LV_OPA_COVER, 0);

    suffix = lv_label_create(parent);
    lv_obj_set_style_text_font(suffix, &font_temperature, 0);
    lv_obj_set_style_text_color(suffix, lvColor, 0);
    lv_obj_set_pos(suffix, left + NUMBER_WIDTH + SUFFIX_OFFSET, y - C_ABOVE_DIGITS);
    lv_label_set_text_static(suffix, "C");
  }

  void onTemperatureChanged(int16_t degreesC)
  {
    if (shown == degreesC)
    {
      return;
    }
    shown = degreesC;
    lv_label_set_text_fmt(number, "%d", static_cast<int>(degreesC));
  }

  // Placeholder for "no active setpoint" (station off) - font 7 only has
  // 0-9, ':', '-', '.' (no letters), so "OFF" isn't renderable; three dashes
  // is the closest equivalent within that character set.
  void showOff()
  {
    if (shown == SHOWN_OFF)
    {
      return;
    }
    shown = SHOWN_OFF;
    lv_label_set_text_static(number, "---");
  }

private:
  static constexpr int32_t SCREEN_WIDTH = 320;
  static constexpr int32_t LEFT_MARGIN = 20;
  static constexpr int32_t DEGREE_RADIUS = 6;
  // From the number box's right edge to the 'C': gap, ring, gap (the
  // glyph's own left offset of 4 px comes on top).
  static constexpr int32_t SUFFIX_OFFSET = 10 + 2 * DEGREE_RADIUS + 6;
  // The advance of DejaVu72's 'C'.
  static constexpr int32_t C_WIDTH = 51;
  static constexpr int32_t TOTAL_WIDTH = NUMBER_WIDTH + SUFFIX_OFFSET + C_WIDTH;
  // The 'C' is 54 px tall, bottom-aligned with the 48 px digits.
  static constexpr int32_t C_ABOVE_DIGITS = 6;
  static constexpr int32_t NOTHING_SHOWN = INT32_MIN;
  static constexpr int32_t SHOWN_OFF = INT32_MIN + 1;

  int32_t y;
  uint32_t color;
  Alignment alignment;
  int32_t shown = NOTHING_SHOWN;
  lv_obj_t *number = nullptr;
  lv_obj_t *ring = nullptr;
  lv_obj_t *suffix = nullptr;
};
