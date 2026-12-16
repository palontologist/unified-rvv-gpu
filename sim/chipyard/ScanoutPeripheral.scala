package chipyard.example

import chisel3._
import chisel3.util._
import freechips.rocketchip.prci._
import freechips.rocketchip.subsystem.{BaseSubsystem, PBUS, SBUS}
import org.chipsalliance.cde.config.{Config, Field, Parameters}
import freechips.rocketchip.diplomacy._
import freechips.rocketchip.regmapper.{HasRegMap, RegField}
import freechips.rocketchip.tilelink._

// Scanout reader: sequentially Gets framebuffer words from shared memory
// over TL (single outstanding Get, the correctness-first version) and
// accumulates count + checksum. This is the D1 proof path from
// docs/display-and-vector-path.md: the display side reads the SAME
// framebuffer memory the graphics accelerator writes (single copy),
// instead of a second internal framebuffer model. Throughput here is
// deliberately minimal (4B Gets, one in flight); burst/beat widening is
// the bandwidth phase, not the correctness phase.
//
// Registers (base 0x9000):
//   0x00 CTRL     W [0]=GO [1]=CLEAR
//   0x04 BASE     W byte address of framebuffer origin
//   0x08 STRIDE   W bytes per row
//   0x0C WIDTH    W words per row
//   0x10 HEIGHT   W rows
//   0x14 STATUS   R [0]=done [1]=error [2]=busy
//   0x18 COUNT    R words read
//   0x1C CHECKSUM R wrapping sum of words read
//   0x20 LAST     R last word read

case class ScanoutParams(address: BigInt = 0x9000)

case object ScanoutKey extends Field[Option[ScanoutParams]](None)

class ScanoutTL(params: ScanoutParams, beatBytes: Int)(implicit p: Parameters)
  extends ClockSinkDomain(ClockSinkParameters())(p) {
  val device = new SimpleDevice("scanout", Seq("tinygpu,scanout"))
  val regNode = TLRegisterNode(Seq(AddressSet(params.address, 0xFFF)), device, "reg/control", beatBytes = beatBytes)
  val memNode = TLClientNode(Seq(TLMasterPortParameters.v1(Seq(TLMasterParameters.v1(
    name = "scanout-read",
    sourceId = IdRange(0, 1),
    supportsProbe = TransferSizes(1, 4),
    supportsGet = TransferSizes(1, 4)
  )))))

  override lazy val module = new ScanoutImpl
  class ScanoutImpl extends Impl {
    val (tl, edge) = memNode.out(0)

    withClockAndReset(clock, reset) {
    val baseReg   = RegInit(0.U(32.W))
    val strideReg = RegInit(0.U(32.W))
    val widthReg  = RegInit(0.U(32.W))
    val heightReg = RegInit(0.U(32.W))
    val state     = RegInit(0.U(2.W))       // 0 idle, 1 issue, 2 wait D
    val row       = RegInit(0.U(32.W))
    val col       = RegInit(0.U(32.W))
    val curAddr   = RegInit(0.U(32.W))
    val count     = RegInit(0.U(32.W))
    val csum      = RegInit(0.U(32.W))
    val lastData  = RegInit(0.U(32.W))
    val doneReg   = RegInit(false.B)
    val errReg    = RegInit(false.B)
    val goPulse   = RegInit(false.B)
    val clrPulse  = RegInit(false.B)

    val (getLegal, getBits) = edge.Get(0.U, curAddr, 2.U)

    tl.a.valid := false.B
    tl.a.bits := DontCare
    tl.d.ready := false.B

      when (goPulse) {
        goPulse := false.B
        doneReg := false.B
        errReg := !getLegal
        row := 0.U; col := 0.U; curAddr := baseReg
        count := 0.U; csum := 0.U
        state := Mux(getLegal && widthReg =/= 0.U && heightReg =/= 0.U, 1.U, 0.U)
        doneReg := !getLegal
      }
      when (clrPulse) {
        clrPulse := false.B
        count := 0.U; csum := 0.U; lastData := 0.U
        doneReg := false.B; errReg := false.B
      }

      when (state === 1.U) {
        tl.a.valid := true.B
        tl.a.bits := getBits
        tl.d.ready := true.B
        when (tl.a.fire) { state := 2.U }
        // Zero-latency slave can return D the same cycle A fires; capture
        // here too (after the a.fire transition so same-cycle D wins).
        when (tl.d.fire) {
          val word = Mux(curAddr(2), tl.d.bits.data(63, 32), tl.d.bits.data(31, 0))
          lastData := word
          csum := csum + word
          count := count + 1.U
          errReg := tl.d.bits.denied || tl.d.bits.corrupt
          when (col + 1.U >= widthReg) {
            col := 0.U
            when (row + 1.U >= heightReg) {
              row := 0.U
              doneReg := true.B
              state := 0.U
            }.otherwise {
              row := row + 1.U
              curAddr := baseReg + (row + 1.U) * strideReg
              state := 1.U
            }
          }.otherwise {
            col := col + 1.U
            curAddr := curAddr + 4.U
            state := 1.U
          }
        }
      }.elsewhen (state === 2.U) {
        tl.d.ready := true.B
        when (tl.d.fire) {
          val word = Mux(curAddr(2), tl.d.bits.data(63, 32), tl.d.bits.data(31, 0))
          lastData := word
          csum := csum + word
          count := count + 1.U
          errReg := tl.d.bits.denied || tl.d.bits.corrupt
          when (col + 1.U >= widthReg) {
            col := 0.U
            when (row + 1.U >= heightReg) {
              row := 0.U
              doneReg := true.B
              state := 0.U
            }.otherwise {
              row := row + 1.U
              curAddr := baseReg + (row + 1.U) * strideReg
              state := 1.U
            }
          }.otherwise {
            col := col + 1.U
            curAddr := curAddr + 4.U
            state := 1.U
          }
        }
      }

    regNode.regmap(
      0x00 -> Seq(RegField.w(2, { (valid: Bool, data: UInt) =>
        when (valid) {
          when (data(0)) { goPulse := true.B }
          when (data(1)) { clrPulse := true.B }
        }; true.B })),
      0x04 -> Seq(RegField.w(32, baseReg)),
      0x08 -> Seq(RegField.w(32, strideReg)),
      0x0C -> Seq(RegField.w(32, widthReg)),
      0x10 -> Seq(RegField.w(32, heightReg)),
      0x14 -> Seq(RegField.r(32, Cat(0.U(29.W), state =/= 0.U, errReg, doneReg))),
      0x18 -> Seq(RegField.r(32, count)),
      0x1C -> Seq(RegField.r(32, csum)),
      0x20 -> Seq(RegField.r(32, lastData))
    )
    }
  }
}

trait CanHavePeripheryScanout { this: BaseSubsystem =>
  private val portName = "scanout"
  p(ScanoutKey).foreach { params =>
    val pbus = locateTLBusWrapper(PBUS)
    val sbus = locateTLBusWrapper(SBUS)
    val dev = LazyModule(new ScanoutTL(params, pbus.beatBytes)(p))
    dev.clockNode := pbus.fixedClockNode
    sbus.coupleFrom(s"port_named_${portName}") { _ := dev.memNode }
    pbus.coupleTo(s"device_named_$portName") {
      dev.regNode := TLFragmenter(pbus.beatBytes, pbus.blockBytes) := _
    }
  }
}

class WithScanout(address: BigInt = 0x9000) extends Config((site, here, up) => {
  case ScanoutKey => Some(ScanoutParams(address = address))
})
