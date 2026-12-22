#pragma once

#include <soldering_station.hpp>

#include "measurement/MeasurementLoop.h"
#include "station/StationFsm.h"
#include "temperature/TemperatureSetpoint.h"
#include "temperature/TipTemperature.h"

// RPC service "status": read-only query of the station's state. Members aren't
// named after what they hold (setpoint, ...) because the shim's function names would clash.
class StatusService : public rpc::status_shim
{
public:
  StatusService(const StationFsm &stationFsm_, const TemperatureSetpoint &temperatureSetpoint_,
                const TipTemperature &tipTemperature_, const uint8_t &appliedDuty_,
                const MeasurementLoop &measurementLoop_)
      : stationFsm(stationFsm_), temperatureSetpoint(temperatureSetpoint_), tipTemperature(tipTemperature_),
        appliedDuty(appliedDuty_), measurementLoop(measurementLoop_)
  {
  }

protected:
  rpc::Status all() override
  {
    // results first: a cycle that starts in between then shows as one more cycle than results, never fewer.
    const uint32_t results = measurementLoop.results();
    return {stationFsm.state(),
            stationFsm.fault(),
            temperatureSetpoint.value(),
            tipTemperature.value(),
            tipTemperature.filteredValue(),
            appliedDuty,
            measurementLoop.cycles(),
            results};
  }

private:
  const StationFsm &stationFsm;
  const TemperatureSetpoint &temperatureSetpoint;
  const TipTemperature &tipTemperature;
  const uint8_t &appliedDuty;
  const MeasurementLoop &measurementLoop;
};
