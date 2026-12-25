// SPDX-License-Identifier: BSD-3-Clause
// Host viewport of the draws aimed at one of the Xenos MSAA sample positions
// (has207/xenia-edge, draw_util.cc). Those titles, mostly UE3, add the position
// of sample 0 to the viewport offset - (-0.25, 0.25) at 2x, (-0.125, -0.125) at
// 4x - for it to see what the pixel center of a draw without MSAA does. The
// host's samples are that far from the center of a host pixel, whatever the
// resolution scale is, so that part of the offset must not scale either.
//
// Runs the production GetHostViewportInfo over a real RegisterFile.
// Links xenia/gpu/register_file.cc, registers.cc and xenos.cc.

#include "xenia/gpu/draw_util.cc"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <utility>

#include "xenia/gpu/vulkan/sample_locations_logic.h"

// What draw_util.cc needs elsewhere, for functions other than the viewport.
namespace cvar {
std::map<std::string, IConfigVar*>* ConfigVars = nullptr;
std::vector<std::string>* config_type_mismatch_warnings = nullptr;
std::multimap<uint32_t, const IConfigVarUpdate*>* IConfigVarUpdate::updates_ =
    nullptr;
}  // namespace cvar
namespace cvars {
bool half_pixel_offset = true;
bool accurate_resolve_number_formats_auto = true;
}  // namespace cvars
namespace xe {
namespace logging {
bool ShouldLog(LogLevel, uint32_t) { return false; }
namespace internal {
std::pair<char*, size_t> GetThreadBuffer() {
  static char buffer[1024];
  return {buffer, sizeof(buffer)};
}
void AppendLogLine(LogLevel, const char, size_t) {}
}  // namespace internal
}  // namespace logging
namespace ui {
int32_t FloatToD3D11Fixed16p8(float) { std::abort(); }
}  // namespace ui
namespace gpu {
const FormatInfo* FormatInfo::Get(uint32_t) { std::abort(); }
const char* FormatInfo::GetName(uint32_t) { std::abort(); }
void TraceWriter::WriteMemoryRead(uint32_t, size_t, const void*) {
  std::abort();
}
void ParseAluInstruction(const ucode::AluInstruction&, xenos::ShaderType,
                         ParsedAluInstruction&) {
  std::abort();
}
void ParseControlFlowExec(const ucode::ControlFlowExecInstruction&, uint32_t,
                          ParsedExecInstruction&) {
  std::abort();
}
namespace texture_util {
uint32_t GetTiledAddressUpperBound2D(uint32_t, uint32_t, uint32_t, uint32_t) {
  std::abort();
}
uint64_t GetTiledAddressUpperBound3D(uint32_t, uint32_t, uint32_t, uint32_t,
                                     uint32_t, uint32_t) {
  std::abort();
}
}  // namespace texture_util
}  // namespace gpu
}  // namespace xe

namespace {

using namespace xe::gpu;
using draw_util::GetViewportInfoArgs;
using draw_util::ViewportInfo;
using xenos::MsaaSamples;

int failures = 0;

#define CHECK_TRUE(expression, ...)                              \
  do {                                                           \
    if (!(expression)) {                                         \
      ++failures;                                                \
      std::fprintf(stderr, "line %d: %s: ", __LINE__, #expression); \
      std::fprintf(stderr, __VA_ARGS__);                         \
      std::fputc('\n', stderr);                                  \
    }                                                            \
  } while (0)

constexpr uint32_t kHostMax = 16384;

struct Draw {
  // Viewport in guest pixels, without the position of a sample.
  float offset[2] = {640.0f, 360.0f};
  float scale[2] = {640.0f, -360.0f};
  // What the guest adds to the offset.
  float sample_offset[2] = {};
  int32_t window_offset_x = 0;
  MsaaSamples msaa_samples = MsaaSamples::k1X;
  bool clip = true;

  uint32_t resolution_scale[2] = {1, 1};
  // Of the host: positions set with VK_EXT_sample_locations, and enough
  // viewportSubPixelBits for the fraction of the viewport origin.
  bool xenos_sample_positions = false;
  bool fractional_viewport_origin = false;
};

GetViewportInfoArgs GetArgs(const Draw& draw) {
  static RegisterFile regs;
  regs = RegisterFile();
  auto set_float = [&](uint32_t reg, float value) {
    std::memcpy(&regs[reg], &value, sizeof(value));
  };
  set_float(XE_GPU_REG_PA_CL_VPORT_XOFFSET,
            draw.offset[0] + draw.sample_offset[0]);
  set_float(XE_GPU_REG_PA_CL_VPORT_YOFFSET,
            draw.offset[1] + draw.sample_offset[1]);
  set_float(XE_GPU_REG_PA_CL_VPORT_XSCALE, draw.scale[0]);
  set_float(XE_GPU_REG_PA_CL_VPORT_YSCALE, draw.scale[1]);
  set_float(XE_GPU_REG_PA_CL_VPORT_ZSCALE, 1.0f);
  reg::PA_CL_VTE_CNTL vte_cntl = {};
  vte_cntl.vport_x_scale_ena = 1;
  vte_cntl.vport_x_offset_ena = 1;
  vte_cntl.vport_y_scale_ena = 1;
  vte_cntl.vport_y_offset_ena = 1;
  vte_cntl.vport_z_scale_ena = 1;
  vte_cntl.vport_z_offset_ena = 1;
  regs[XE_GPU_REG_PA_CL_VTE_CNTL] = vte_cntl.value;
  reg::PA_CL_CLIP_CNTL clip_cntl = {};
  clip_cntl.dx_clip_space_def = 1;
  clip_cntl.clip_disable = !draw.clip;
  regs[XE_GPU_REG_PA_CL_CLIP_CNTL] = clip_cntl.value;
  // Direct3D 9 pixel centers, half a pixel to add.
  reg::PA_SU_VTX_CNTL vtx_cntl = {};
  vtx_cntl.pix_center = xenos::PixelCenter::kD3DZero;
  regs[XE_GPU_REG_PA_SU_VTX_CNTL] = vtx_cntl.value;
  reg::PA_SU_SC_MODE_CNTL mode_cntl = {};
  mode_cntl.vtx_window_offset_enable = 1;
  regs[XE_GPU_REG_PA_SU_SC_MODE_CNTL] = mode_cntl.value;
  reg::PA_SC_WINDOW_OFFSET window_offset = {};
  window_offset.window_x_offset = draw.window_offset_x;
  regs[XE_GPU_REG_PA_SC_WINDOW_OFFSET] = window_offset.value;
  reg::RB_SURFACE_INFO surface_info = {};
  surface_info.surface_pitch = 1280;
  surface_info.msaa_samples = draw.msaa_samples;
  regs[XE_GPU_REG_RB_SURFACE_INFO] = surface_info.value;

  GetViewportInfoArgs args{};
  args.Setup(draw.resolution_scale[0], draw.resolution_scale[1],
             xe::divisors::MagicDiv(draw.resolution_scale[0]),
             xe::divisors::MagicDiv(draw.resolution_scale[1]), false, kHostMax,
             kHostMax, true, reg::RB_DEPTHCONTROL{}, false, true, false,
             draw.fractional_viewport_origin, draw.xenos_sample_positions);
  args.SetupRegisterValues(regs);
  return args;
}

ViewportInfo GetViewport(const Draw& draw) {
  GetViewportInfoArgs args = GetArgs(draw);
  ViewportInfo info{};
  draw_util::GetHostViewportInfo(&args, info);
  return info;
}

// The guest's X or Y in the clip space (W is 1) seen at a host position.
double NdcAtHostPosition(const ViewportInfo& info, uint32_t axis,
                         double position) {
  double half_extent = double(info.xy_extent[axis]) * 0.5;
  double host_ndc = (position - double(info.xy_offset[axis]) -
                     double(info.xy_offset_fraction[axis])) /
                        half_extent -
                    1.0;
  return (host_ndc - double(info.ndc_offset[axis])) /
         double(info.ndc_scale[axis]);
}

double HostPosition(const ViewportInfo& info, uint32_t axis, double ndc) {
  double half_extent = double(info.xy_extent[axis]) * 0.5;
  return double(info.xy_offset[axis]) + double(info.xy_offset_fraction[axis]) +
         half_extent * (1.0 + double(info.ndc_scale[axis]) * ndc +
                        double(info.ndc_offset[axis]));
}

bool IsNear(double a, double b, double tolerance = 1.0 / 256.0) {
  return std::abs(a - b) <= tolerance;
}

bool AreEqual(const ViewportInfo& a, const ViewportInfo& b) {
  return !std::memcmp(&a, &b, sizeof(a));
}

void SetSampleOffset(Draw& draw, MsaaSamples msaa_samples, uint32_t sample) {
  const int8_t* position = msaa_samples == MsaaSamples::k4X
                               ? draw_util::kXenosSamplePositions4x[sample]
                               : draw_util::kXenosSamplePositions2x[sample];
  for (uint32_t axis = 0; axis < 2; ++axis) {
    draw.sample_offset[axis] = float(position[axis]) / 16.0f;
  }
}

// Where the host has the first guest sample, from what is given to Vulkan.
void GetHostSample0(MsaaSamples msaa_samples, float position_out[2]) {
  namespace locations = vulkan::sample_locations;
  locations::SampleLocation2D mapped[4];
  bool is_4x = msaa_samples == MsaaSamples::k4X;
  locations::BuildXenosHostSampleLocations(is_4x ? 4 : 2, false, 0.0f, 0.9375f,
                                           mapped);
  uint32_t host_sample =
      is_4x ? 0 : draw_util::GetD3D10SampleIndexForGuest2xMSAA(0, true);
  position_out[0] = mapped[host_sample].x;
  position_out[1] = mapped[host_sample].y;
}

constexpr uint32_t kScales[][2] = {{1, 1}, {2, 2}, {3, 3}, {4, 4},
                                   {7, 7}, {2, 1}, {1, 3}};

// Depth laid down without MSAA, then drawn over with it, sample 0 aimed at the
// pixel centers: in every host pixel, both see the same point of the geometry.
void TestSample0OverDepthWithoutMsaa() {
  for (MsaaSamples msaa_samples : {MsaaSamples::k2X, MsaaSamples::k4X}) {
    float sample_0[2];
    GetHostSample0(msaa_samples, sample_0);
    for (const uint32_t(&scale)[2] : kScales) {
      for (bool fractional_viewport_origin : {false, true}) {
        for (bool clip : {true, false}) {
          // The second one is the right-hand tile of predicated tiling.
          for (int32_t window_offset_x : {0, -608}) {
            Draw depth;
            depth.window_offset_x = window_offset_x;
            depth.clip = clip;
            depth.fractional_viewport_origin = fractional_viewport_origin;
            std::memcpy(depth.resolution_scale, scale, sizeof(scale));
            Draw scene = depth;
            scene.msaa_samples = msaa_samples;
            scene.xenos_sample_positions = true;
            SetSampleOffset(scene, msaa_samples, 0);
            ViewportInfo depth_viewport = GetViewport(depth);
            ViewportInfo scene_viewport = GetViewport(scene);
            for (uint32_t axis = 0; axis < 2; ++axis) {
              double pixels_per_ndc = std::abs(double(depth.scale[axis])) *
                                      double(scale[axis]);
              for (uint32_t pixel : {0u, 1u, 2u, 5u, 100u, 601u}) {
                double off_by =
                    (NdcAtHostPosition(scene_viewport, axis,
                                       double(pixel) + sample_0[axis]) -
                     NdcAtHostPosition(depth_viewport, axis,
                                       double(pixel) + 0.5)) *
                    pixels_per_ndc;
                CHECK_TRUE(
                    IsNear(off_by, 0.0),
                    "%ux MSAA at %ux%u, %c, host pixel %u, window offset %d, "
                    "fractional origin %d, clip %d: %g host pixels off",
                    1u << uint32_t(msaa_samples), scale[0], scale[1],
                    "xy"[axis], pixel, window_offset_x,
                    fractional_viewport_origin, clip, off_by);
              }
            }
          }
        }
      }
    }
  }
}

// Every sample can be aimed at, and only the part of the offset within a pixel
// stays as is.
void TestEverySample() {
  for (MsaaSamples msaa_samples : {MsaaSamples::k2X, MsaaSamples::k4X}) {
    for (uint32_t sample = 0; sample < (1u << uint32_t(msaa_samples));
         ++sample) {
      for (bool fractional_viewport_origin : {false, true}) {
        Draw draw;
        draw.offset[0] = 320.0f;
        draw.offset[1] = 517.0f;
        draw.msaa_samples = msaa_samples;
        draw.resolution_scale[0] = 3;
        draw.resolution_scale[1] = 2;
        draw.xenos_sample_positions = true;
        draw.fractional_viewport_origin = fractional_viewport_origin;
        SetSampleOffset(draw, msaa_samples, sample);
        ViewportInfo viewport = GetViewport(draw);
        for (uint32_t axis = 0; axis < 2; ++axis) {
          for (double ndc : {-0.5, 0.0, 0.25}) {
            double expected = (double(draw.offset[axis]) + 0.5 +
                               double(draw.scale[axis]) * ndc) *
                                  double(draw.resolution_scale[axis]) +
                              double(draw.sample_offset[axis]);
            double actual = HostPosition(viewport, axis, ndc);
            CHECK_TRUE(IsNear(actual, expected),
                       "%ux MSAA, sample %u, %c: %g, expected %g",
                       1u << uint32_t(msaa_samples), sample, "xy"[axis], actual,
                       expected);
          }
        }
      }
    }
  }
}

// Any other draw gets the same viewport as without the positions.
void TestOtherDraws() {
  struct Case {
    const char* name;
    MsaaSamples msaa_samples;
    uint32_t scale;
    float sample_offset[2];
  };
  const Case cases[] = {
      {"no resolution scaling, 2x", MsaaSamples::k2X, 1, {-0.25f, 0.25f}},
      {"no resolution scaling, 4x", MsaaSamples::k4X, 1, {-0.125f, -0.125f}},
      {"no MSAA", MsaaSamples::k1X, 2, {-0.25f, 0.25f}},
      {"no offset, 2x", MsaaSamples::k2X, 2, {0.0f, 0.0f}},
      {"no offset, 4x", MsaaSamples::k4X, 3, {0.0f, 0.0f}},
      {"half a pixel", MsaaSamples::k4X, 2, {-0.5f, -0.5f}},
      {"only one axis", MsaaSamples::k2X, 2, {-0.25f, 0.0f}},
      {"the other diagonal", MsaaSamples::k2X, 2, {0.25f, 0.25f}},
      {"a 4x position at 2x", MsaaSamples::k2X, 2, {-0.125f, -0.125f}},
      {"a 2x position at 4x", MsaaSamples::k4X, 2, {-0.25f, 0.25f}},
      {"axes of different samples", MsaaSamples::k4X, 2, {-0.375f, -0.375f}},
  };
  for (const Case& test_case : cases) {
    for (bool clip : {true, false}) {
      for (bool fractional_viewport_origin : {false, true}) {
        Draw draw;
        draw.msaa_samples = test_case.msaa_samples;
        draw.resolution_scale[0] = test_case.scale;
        draw.resolution_scale[1] = test_case.scale;
        draw.clip = clip;
        draw.fractional_viewport_origin = fractional_viewport_origin;
        std::memcpy(draw.sample_offset, test_case.sample_offset,
                    sizeof(draw.sample_offset));
        ViewportInfo standard = GetViewport(draw);
        draw.xenos_sample_positions = true;
        CHECK_TRUE(AreEqual(GetViewport(draw), standard),
                   "%s (clip %d, fractional origin %d)", test_case.name, clip,
                   fractional_viewport_origin);
      }
    }
  }
}

// The host at its own positions: the whole offset scales, as always.
void TestStandardPositions() {
  Draw draw;
  draw.msaa_samples = MsaaSamples::k2X;
  draw.resolution_scale[0] = 2;
  draw.resolution_scale[1] = 2;
  SetSampleOffset(draw, MsaaSamples::k2X, 0);
  ViewportInfo viewport = GetViewport(draw);
  CHECK_TRUE(IsNear(HostPosition(viewport, 0, 0.0), 2.0 * 640.25), "x at %g",
             HostPosition(viewport, 0, 0.0));
  CHECK_TRUE(IsNear(HostPosition(viewport, 1, 0.0), 2.0 * 360.75), "y at %g",
             HostPosition(viewport, 1, 0.0));
}

// The area drawn to is that of the guest's viewport, even where an edge of it
// is so close to the next pixel that the moved offset would cross it.
void TestBounds() {
  for (float fraction : {0.0f, 0.1f, 0.3f, 0.7f, 0.95f}) {
    for (uint32_t sample = 0; sample < 4; ++sample) {
      Draw draw;
      draw.offset[0] = 200.0f;
      draw.offset[1] = 200.0f;
      draw.scale[0] = 100.0f + fraction;
      draw.scale[1] = -(50.0f + fraction);
      draw.msaa_samples = MsaaSamples::k4X;
      draw.resolution_scale[0] = 3;
      draw.resolution_scale[1] = 3;
      SetSampleOffset(draw, MsaaSamples::k4X, sample);
      ViewportInfo standard = GetViewport(draw);
      draw.xenos_sample_positions = true;
      ViewportInfo viewport = GetViewport(draw);
      for (uint32_t axis = 0; axis < 2; ++axis) {
        CHECK_TRUE(viewport.xy_offset[axis] == standard.xy_offset[axis] &&
                       viewport.xy_extent[axis] == standard.xy_extent[axis],
                   "scale %g, sample %u, %c: %d +%u, expected %d +%u",
                   draw.scale[axis], sample, "xy"[axis],
                   viewport.xy_offset[axis], viewport.xy_extent[axis],
                   standard.xy_offset[axis], standard.xy_extent[axis]);
      }
    }
  }
}

// The backends reuse the last viewport while its arguments are equal.
void TestReuse() {
  Draw draw;
  draw.msaa_samples = MsaaSamples::k2X;
  draw.resolution_scale[0] = 2;
  draw.resolution_scale[1] = 2;
  draw.xenos_sample_positions = true;
  SetSampleOffset(draw, MsaaSamples::k2X, 0);
  GetViewportInfoArgs args = GetArgs(draw);
  CHECK_TRUE(args == GetArgs(draw), "the same draw");
  Draw other = draw;
  other.xenos_sample_positions = false;
  CHECK_TRUE(!(args == GetArgs(other)), "other positions");
  other = draw;
  other.msaa_samples = MsaaSamples::k4X;
  CHECK_TRUE(!(args == GetArgs(other)), "another sample count");
}

// The positions the viewport is compared with are those the host is given.
void TestTables() {
  namespace locations = vulkan::sample_locations;
  CHECK_TRUE(!std::memcmp(draw_util::kXenosSamplePositions2x,
                          locations::kXenosSamplePositions2xSubpixel,
                          sizeof(draw_util::kXenosSamplePositions2x)),
             "2x");
  CHECK_TRUE(!std::memcmp(draw_util::kXenosSamplePositions4x,
                          locations::kXenosSamplePositions4xSubpixel,
                          sizeof(draw_util::kXenosSamplePositions4x)),
             "4x");
}

}  // namespace

int main() {
  TestSample0OverDepthWithoutMsaa();
  TestEverySample();
  TestOtherDraws();
  TestStandardPositions();
  TestBounds();
  TestReuse();
  TestTables();
  if (failures) {
    std::fprintf(stderr, "v060_viewport_sample_positions_test: %d failed\n",
                 failures);
    return 1;
  }
  std::printf("v060_viewport_sample_positions_test: PASS\n");
  return 0;
}
