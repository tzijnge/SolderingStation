#pragma once

// LVGL's assert handler (LV_ASSERT_HANDLER, see lv_conf.h) calls this C
// function, defined in main.cpp, which stops the station through panic():
// heater off, error screen. LVGL's default handler is an endless loop, which
// only the watchdog would end.
#ifdef __cplusplus
extern "C"
{
#endif
  void lvgl_assert_failed(const char *file, int line);
#ifdef __cplusplus
}
#endif

#define LV_ASSERT_HANDLER lvgl_assert_failed(__FILE__, __LINE__);
