#include "rule_engine.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>

namespace {

gw::TelemetryFrame make_normal_frame() {
    gw::TelemetryFrame f;
    std::memset(&f, 0, sizeof(f));
    f.valid_mask = gw::TELEMETRY_VALID_AP3216C | gw::TELEMETRY_VALID_ICM20608;
    f.als = 350;
    f.ps = 30;
    f.accel_x_g = 0.0f;
    f.accel_y_g = 0.0f;
    f.accel_z_g = 1.0f;
    return f;
}

void test_als_alarm_mute_and_recover() {
    gw::GatewayConfig cfg;
    gw::RuleEngine engine(cfg);

    // 1. 正常状态
    gw::TelemetryFrame f = make_normal_frame();
    gw::AlarmDecision d = engine.evaluate(f);
    assert(!d.active && !d.led_on && !d.beep_on && !d.state_changed);

    // 2. 光照骤降越限 -> 红灯亮 + 蜂鸣器响
    f.als = 20;
    d = engine.evaluate(f);
    assert(d.active && d.led_on && d.beep_on && d.state_changed);

    // 3. 按下 KEY0 消音 -> 红灯仍亮，蜂鸣器静音
    d = engine.mute_alarm();
    assert(d.active && d.muted && d.led_on && !d.beep_on);

    // 4. 持续越限期间保持静音
    d = engine.evaluate(f);
    assert(d.active && d.muted && d.led_on && !d.beep_on && !d.state_changed);

    // 5. 光照恢复正常 -> 自动灭灯并复位消音标志
    f.als = 300;
    d = engine.evaluate(f);
    assert(!d.active && !d.muted && !d.led_on && !d.beep_on && d.state_changed);

    // 6. 再次越限 -> 蜂鸣器必须能重新响起！
    f.als = 15;
    d = engine.evaluate(f);
    assert(d.active && !d.muted && d.led_on && d.beep_on && d.state_changed);

    std::cout << "[PASS] test_als_alarm_mute_and_recover\n";
}

void test_ps_and_vibration_rules() {
    gw::GatewayConfig cfg;
    gw::RuleEngine engine(cfg);

    gw::TelemetryFrame f = make_normal_frame();
    f.ps = 450;  // > 200
    gw::AlarmDecision d = engine.evaluate(f);
    assert(d.active && d.beep_on);

    f = make_normal_frame();
    f.accel_z_g = 1.80f;  // delta = 0.80g > 0.50g
    d = engine.evaluate(f);
    assert(d.active && d.beep_on);

    std::cout << "[PASS] test_ps_and_vibration_rules\n";
}

void test_config_loading() {
    const std::string path = "/tmp/gw_test_cfg.conf";
    {
        std::ofstream ofs(path.c_str());
        ofs << "# test config\n"
            << "als_low_threshold = 120\n"
            << "ps_high_threshold = 350\n"
            << "accel_delta_threshold_g = 0.75\n"
            << "sample_interval_ms = 100\n"
            << "log_level = DEBUG\n";
    }

    gw::GatewayConfig cfg;
    assert(gw::load_gateway_config(path, cfg));
    assert(cfg.als_low_threshold == 120);
    assert(cfg.ps_high_threshold == 350);
    assert(cfg.accel_delta_threshold_g > 0.74f && cfg.accel_delta_threshold_g < 0.76f);
    assert(cfg.sample_interval_ms == 100);
    assert(cfg.log_level == "DEBUG");

    std::remove(path.c_str());
    std::cout << "[PASS] test_config_loading\n";
}

}  // namespace

int main() {
    test_als_alarm_mute_and_recover();
    test_ps_and_vibration_rules();
    test_config_loading();
    std::cout << "=== ALL RULE ENGINE TESTS PASSED ===\n";
    return 0;
}