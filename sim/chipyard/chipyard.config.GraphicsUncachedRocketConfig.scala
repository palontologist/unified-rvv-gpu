package chipyard

import org.chipsalliance.cde.config.{Config}

// Rocket + graphics accelerator with the framebuffer in an UNCACHED
// TileLink RAM window at 0x40000000 (16 KiB), instead of cached DRAM.
// Coherence option #2 (docs/coherence-experiment.md): CPU accesses to the
// framebuffer are PMA-uncacheable, so Variant A of the shared-framebuffer
// test must return 1011 (fresh) where GraphicsRocketConfig returns 1012.
//
// Build from chipyard/sims/verilator:
//   make CONFIG=chipyard.GraphicsUncachedRocketConfig
// Run: graphics_shared_fb_test built with -DFB_ADDR=0x40000000u
class GraphicsUncachedRocketConfig extends Config(
  new chipyard.example.WithGraphics(address = 0x8000) ++
  new chipyard.example.WithDecodeKv(useAXI4 = false) ++
  new chipyard.example.WithScanout(address = 0x9000) ++
  new chipyard.example.WithFrameBufferRam ++
  new freechips.rocketchip.rocket.WithNHugeCores(1) ++
  new freechips.rocketchip.subsystem.WithoutTLMonitors ++
  new chipyard.config.AbstractConfig)
