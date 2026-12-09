package chipyard

import org.chipsalliance.cde.config.{Config}

// Same SoC as GraphicsRocketConfig, but the L2 is replaced by TileLink's
// broadcast coherence manager (WithBroadcastManager). This tests whether the
// stale CPU read after accelerator writes is an artifact of the SiFive
// inclusive L2 implementation: TileLink requires an outer cache to probe
// inner copies before acknowledging a device Put (spec 1.9.3).
//
// Build from chipyard/sims/verilator:
//   make CONFIG=chipyard.GraphicsBroadcastRocketConfig
class GraphicsBroadcastRocketConfig extends Config(
  new chipyard.config.WithBroadcastManager ++
  new chipyard.example.WithGraphics(address = 0x8000) ++
  new chipyard.example.WithDecodeKv(useAXI4 = false) ++
  new freechips.rocketchip.rocket.WithNHugeCores(1) ++
  new freechips.rocketchip.subsystem.WithoutTLMonitors ++
  new chipyard.config.AbstractConfig)
