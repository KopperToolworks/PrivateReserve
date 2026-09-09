#pragma once

// Bench calibration tolerates a weak field only while the magnet is detected.
// Communication health remains mandatory; normal motion requires a good field.
inline bool encoderMotionHealthy(bool fresh, bool detected, bool weak,
                                 bool strong, bool bench, bool calibrating) {
  return fresh && detected && !strong && (!weak || (bench && calibrating));
}
