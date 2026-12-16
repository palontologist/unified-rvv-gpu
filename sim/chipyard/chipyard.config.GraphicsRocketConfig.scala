package chipyard

import org.chipsalliance.cde.config.{Config}

// Rocket + tiny-gpu graphics accelerator (and decode_kv, so the submission-path
// baseline can be re-run on the same build).
//
// Build from chipyard/sims/verilator:
//   make CONFIG=chipyard.GraphicsRocketConfig
class GraphicsRocketConfig extends Config(
  new chipyard.example.WithGraphics(address = 0x8000) ++
  new chipyard.example.WithDecodeKv(useAXI4 = false) ++
  new chipyard.example.WithScanout(address = 0x9000) ++
  new freechips.rocketchip.rocket.WithNHugeCores(1) ++
  new freechips.rocketchip.subsystem.WithoutTLMonitors ++
  new chipyard.config.AbstractConfig)
