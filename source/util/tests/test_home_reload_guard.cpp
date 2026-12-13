/* Copyright (C) 2026 BBHEN (BlueBerryHEN) */

#include "home_reload_guard.hpp"

#include <cassert>
#include <cstdio>

using bbhen::shellui::HomeReloadGuard;

static void test_waits_for_settle_after_request() {
  HomeReloadGuard guard;
  guard.request_reload(1000);
  assert(guard.is_pending());
  // Too early (< 400ms settle)
  assert(!guard.should_execute_reload(1100));
  assert(!guard.should_execute_reload(1399));
  // Settled and no input ever observed -> executes once
  assert(guard.should_execute_reload(1400));
  assert(!guard.is_pending());
  assert(!guard.should_execute_reload(2000));
}

static void test_blocks_reload_while_controller_moving_or_pressed() {
  HomeReloadGuard guard;
  guard.request_reload(1000);

  // User presses Cross at 1100ms and holds it past settle time
  guard.note_input(true, 1100);
  assert(!guard.should_execute_reload(1500));

  // User releases at 1600ms -> still within 650ms quiet window (until 2250ms)
  guard.note_input(false, 1600);
  assert(!guard.should_execute_reload(1900));
  assert(!guard.should_execute_reload(2249));

  // Quiet window (650ms since release at 1600 -> 2250ms) satisfied
  assert(guard.should_execute_reload(2250));
  assert(!guard.is_pending());
}

static void test_analog_deadzone_and_button_detection() {
  // Small stick drift inside deadzone does not count as active
  assert(!HomeReloadGuard::is_gamepad_active(0, 0, 0, 0.05f, -0.15f, 0.19f, 0.0f));
  // Deflection beyond deadzone counts as active
  assert(HomeReloadGuard::is_gamepad_active(0, 0, 0, 0.25f, 0.0f, 0.0f, 0.0f));
  assert(HomeReloadGuard::is_gamepad_active(0, 0, 0, 0.0f, 0.0f, 0.0f, -0.8f));
  // Any button bit counts as active
  assert(HomeReloadGuard::is_gamepad_active(1U, 0, 0, 0.0f, 0.0f, 0.0f, 0.0f));
  assert(HomeReloadGuard::is_gamepad_active(0, 128U, 0, 0.0f, 0.0f, 0.0f, 0.0f));
  assert(HomeReloadGuard::is_gamepad_active(0, 0, 128U, 0.0f, 0.0f, 0.0f, 0.0f));
}

static void test_suppresses_input_during_and_after_reload() {
  HomeReloadGuard guard;
  assert(!guard.should_suppress_input(1000));

  guard.begin_reload();
  assert(guard.should_suppress_input(1000));
  assert(guard.should_suppress_input(1050));

  guard.end_reload(1100);
  // Still suppressed during 300ms post-reload settle window
  assert(guard.should_suppress_input(1100));
  assert(guard.should_suppress_input(1399));
  // Cleared after 300ms
  assert(!guard.should_suppress_input(1400));
}

int main() {
  test_waits_for_settle_after_request();
  test_blocks_reload_while_controller_moving_or_pressed();
  test_analog_deadzone_and_button_detection();
  test_suppresses_input_during_and_after_reload();
  std::puts("All BBHEN HomeReloadGuard tests passed!");
  return 0;
}
