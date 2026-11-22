/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <aidl/android/hardware/thermal/TemperatureType.h>

namespace aidl {
namespace android {
namespace hardware {
namespace thermal {
namespace impl {
namespace samsung {

class Thermistor {
  public:
    Thermistor(std::string name, TemperatureType type, bool conditional, bool enabled)
        : mName(std::move(name)), mType(type), mConditional(conditional), mEnabled(enabled) {}
    virtual ~Thermistor() = default;

    virtual bool is_available() const = 0;
    virtual int get_temperature() const = 0;

    const std::string& get_name() const { return mName; }
    TemperatureType get_type() const { return mType; }
    bool is_conditional() const { return mConditional; }
    bool is_enabled() const { return mEnabled; }
    void set_enabled(bool enabled) { mEnabled = enabled; }

  protected:
    std::string mName;
    TemperatureType mType;
    bool mConditional;
    bool mEnabled;
};

class ReadableThermistor : public Thermistor {
  public:
    ReadableThermistor(std::string name, TemperatureType type, std::vector<std::string> paths,
                       double scale, bool conditional, bool init_enabled);
    ReadableThermistor(std::string name, TemperatureType type, std::string path, double scale,
                       bool conditional, bool init_enabled);
    ~ReadableThermistor() override = default;

    bool is_available() const override;
    int get_temperature() const override;

  private:
    std::string get_available_path(const std::vector<std::string>& paths);

    std::string mPath;
    double mScale;
    bool mAvailable;
};

class ThermistorGroup {
  public:
    ThermistorGroup() = default;
    virtual ~ThermistorGroup() = default;

    virtual void set_enabled(bool enabled);
    virtual void get_temperatures(std::map<std::string, int>* temps);
    virtual void get_types(std::map<std::string, TemperatureType>* types);

  protected:
    std::vector<std::unique_ptr<Thermistor>> mThermistors;
};

class BasicThermistorGroup : public ThermistorGroup {
  public:
    BasicThermistorGroup();
    ~BasicThermistorGroup() override = default;
};

class QcModemThermistorGroup : public ThermistorGroup {
  public:
    QcModemThermistorGroup();
    ~QcModemThermistorGroup() override = default;
};

}  // namespace samsung
}  // namespace impl
}  // namespace thermal
}  // namespace hardware
}  // namespace android
}  // namespace aidl
