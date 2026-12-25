#include "prometheus/climate.hpp"

namespace prometheus {

lanot_err_t ClimateSensor::read(Climate* out) {
  lanot_err_t error = lanot_hdc1080_module.probe(&config_, &root_);
  if (error != LANOT_OK) return error;
  Node* sensor = root_.first_child();
  error = lanot_hdc1080_read(sensor, 1, out->temperature, out->humidity);
  lanot_hdc1080_module.remove(sensor);
  lanot_node_destroy(sensor);
  return error;
}

}  // namespace prometheus
