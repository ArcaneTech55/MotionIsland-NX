"""Cheaper pixel shaders with the same results (version 1.2, Resort).

    python edits_tev.py <aurora's lib folder>

GX's colour stages ran in 32-bit integers for every pixel: multiplies of three instructions, about ten int <-> float
conversions a channel (a quarter of the normal rate on Maxwell) and wrap-around steps for values that cannot leave
0..255. Resort's menus draw about 18 screens of such pixels a frame: 26 ms of GPU time at the 460 MHz of handheld mode.
Everything GX computes here is an integer below 2^19, which a float holds exactly, so the same formulas now run in floats:
  - registers read by a stage are wrapped to 8 bits once per draw on the CPU, not for each pixel;
  - a value is only wrapped where it can be out of range (tracked over the stages);
  - c + (c >> 7) is rint(c * 256 / 255), floor(n / 256) is rint((n - 127.5) / 256), for every value that can occur;
  - rint is an fma with 1.5 * 2^23 and a subtraction, both at full rate.
shaderc/test_tev.cpp compares all of it with the integer version. The shader texts change, so the shaders shipped in
<game>/deko have to be compiled again: shaderc/README.md."""
import sys
from pathlib import Path
LIB = Path(sys.argv[1])


def edit(rel, marker, *pairs):
    p = LIB / rel
    s = p.read_bytes().decode("utf8")
    if marker in s:
        return
    nl = "\r\n" if "\r\n" in s else "\n"
    s = s.replace("\r\n", "\n")
    for old, new in pairs:
        if s.count(old) != 1:
            sys.exit(f"edits_tev.py: {rel}: expected once, found {s.count(old)} times: {old[:90]!r}")
        s = s.replace(old, new)
    p.write_bytes(s.replace("\n", nl).encode("utf8"))


edit("gx/shader_info.cpp", "wrap_tev_reg",
     ("Vec4<float> texture_size_bias(const gfx::TextureBind& tex) {\n",
      "// A TEV register as the 8-bit inputs a, b and c of a stage see it: the low 8 bits, 0..255.\n"
      "Vec4<float> wrap_tev_reg(const Vec4<float>& reg) {\n"
      "  const auto wrap = [](float v) { return static_cast<float>(static_cast<int>(std::lrintf(v * 255.0f)) & 0xFF); };\n"
      "  return {wrap(reg.x()), wrap(reg.y()), wrap(reg.z()), wrap(reg.w())};\n}\n\n"
      "// xy: 1 / (128 * size), what a coordinate in 1/128 texels is multiplied with.\n"
      "Vec4<float> texture_size_bias(const gfx::TextureBind& tex) {\n"),
     ("  std::memset(staged.data() + stagedSize, 0, 8); // pad\n  stagedSize += 8;\n",
      "  stage_f32(12582912.0f); // rint_bias: 1.5 * 2^23 (tev_rint in shader.cpp)\n  stage_f32(0.0f);\n"),
     ("  return {width, height, tex.texObj.lod_bias() + vpBias, 0.0f};\n",
      "  return {1.0f / (width * 128.0f), 1.0f / (height * 128.0f), tex.texObj.lod_bias() + vpBias, 0.0f};\n"),
     ("  info.uniformSize += loadsTevRegs.count() * sizeof(Vec4<float>);\n",
      "  info.uniformSize += loadsTevRegs.count() * 2 * sizeof(Vec4<float>);  // each with its wrapped form\n"),
     ("      buf.append(g_gxState.colorRegs[i]);\n",
      "      buf.append(g_gxState.colorRegs[i]);\n      buf.append(wrap_tev_reg(g_gxState.colorRegs[i]));\n"))

edit("gx/shader.cpp", "TevRange",
     ("    pad: vec2u,\n", "    rint_bias: vec2f,\n"),
     # -- arithmetic of a stage
     ("""static std::string tev_regular_op(GXTevOp op, GXTevBias bias, GXTevScale scale, std::string_view a,
                                  std::string_view b, std::string_view c, std::string_view d,
                                  std::string_view suffix) {
  CHECK(op == GX_TEV_ADD || op == GX_TEV_SUB, "invalid regular tev op {}", underlying(op));
  return fmt::format("tev_regular_{4}({0}, {1}, {2}, {3}, {5}, {6}, {7})", a, b, c, d, suffix,
                     tev_bias_i32(bias), tev_scale_index(scale), op == GX_TEV_SUB ? "true" : "false");
}
""",
      """// What is known of `prev` and `tevreg0..2` while the stages are written out (edits_tev.py).
struct TevRange {
  // color and alpha of each register: still the uniform, or known to lie in 0..1
  std::array<bool, 4> uniformRgb{}, uniformAlpha{}, unitRgb{}, unitAlpha{};
};
static std::string_view tev_reg_uniform(int reg) {
  static constexpr std::array names{"ubuf.tevprev_byte"sv, "ubuf.tevreg0_byte"sv, "ubuf.tevreg1_byte"sv,
                                    "ubuf.tevreg2_byte"sv};
  return names[reg];
}
struct TevRegArg {
  int reg = -1;
  bool alpha = false;
};
static TevRegArg tev_color_arg(GXTevColorArg arg) {
  if (arg > GX_CC_A2) {
    return {};
  }
  return {static_cast<int>(arg) / 2, (static_cast<int>(arg) & 1) != 0};
}
static TevRegArg tev_alpha_arg(GXTevAlphaArg arg) {
  return arg <= GX_CA_A2 ? TevRegArg{static_cast<int>(arg), true} : TevRegArg{};
}
// `expr` cannot leave 0..1: textures, rasterized colors and constants always, registers after a clamped stage.
static bool tev_arg_unit(const TevRange& range, TevRegArg arg) {
  return arg.reg < 0 || (arg.alpha ? range.unitAlpha : range.unitRgb)[arg.reg];
}
// Input a, b or c of a regular stage as an integer 0..255.
static std::string tev_byte_arg(const TevRange& range, TevRegArg arg, bool wide, const std::string& expr) {
  const auto suffix = wide ? "vec3f"sv : "f32"sv;
  if (arg.reg >= 0 && (arg.alpha ? range.uniformAlpha : range.uniformRgb)[arg.reg]) {
    const auto name = tev_reg_uniform(arg.reg);
    return !arg.alpha ? fmt::format("{}.rgb", name) : wide ? fmt::format("vec3f({}.a)", name) : fmt::format("{}.a", name);
  }
  if (expr == "vec3f(0.0)" || expr == "0.0") {
    return expr;
  }
  return fmt::format("tev_{}_{}({})", tev_arg_unit(range, arg) ? "unit"sv : "wrap"sv, suffix, expr);
}
static std::string tev_regular_op(GXTevOp op, GXTevBias bias, GXTevScale scale, std::string_view a,
                                  std::string_view b, std::string_view c, std::string_view d,
                                  std::string_view suffix) {
  CHECK(op == GX_TEV_ADD || op == GX_TEV_SUB, "invalid regular tev op {}", underlying(op));
  const bool half = scale == GX_CS_DIVIDE_2;
  const std::string dByte =
      d == "vec3f(0.0)" || d == "0.0" ? std::string(d) : fmt::format("tev_unit_{}({})", suffix, d);
  const auto lerp = fmt::format("tev_lerp_{}({}, {}, {}, {}, {}, {}, {}, {})", suffix, a, b, c, dByte,
                                bias == GX_TB_ADDHALF ? "128.0"sv : bias == GX_TB_SUBHALF ? "-128.0"sv : "0.0"sv,
                                scale == GX_CS_SCALE_2 ? "2.0"sv : scale == GX_CS_SCALE_4 ? "4.0"sv : "1.0"sv,
                                half ? "0.0"sv : op == GX_TEV_SUB ? "127.0"sv : "128.0"sv,
                                op == GX_TEV_SUB ? "-1.0"sv : "1.0"sv);
  return half ? fmt::format("(tev_half_{}({}) / 255.0)", suffix, lerp) : fmt::format("({} / 255.0)", lerp);
}
"""),
     ("static std::string tev_color_op(GXTevOp op, GXTevBias bias, GXTevScale scale, bool clamp,\n"
      "                                std::string_view a, std::string_view b, std::string_view c, std::string_view d) {\n"
      "  const auto overflow = [](std::string_view reg) { return fmt::format(\"tev_overflow_vec3f({})\", reg); };\n"
      "  std::string expr = tev_op(op, bias, scale, overflow(a), overflow(b), overflow(c), d, \"vec3(0)\"sv, \"vec3f\"sv);\n",
      """static std::string tev_color_op(const TevRange& range, const TevStage& stage, const std::string& a,
                                const std::string& b, const std::string& c, const std::string& d) {
  const auto op = stage.colorOp.op;
  const auto bias = stage.colorOp.bias;
  const auto scale = stage.colorOp.scale;
  const bool clamp = stage.colorOp.clamp;
  const auto argA = tev_color_arg(stage.colorPass.a), argB = tev_color_arg(stage.colorPass.b),
             argC = tev_color_arg(stage.colorPass.c);
  const auto overflow = [&](TevRegArg arg, const std::string& reg) {
    return tev_arg_unit(range, arg) ? reg : fmt::format("tev_overflow_vec3f({})", reg);
  };
  const bool regular = op == GX_TEV_ADD || op == GX_TEV_SUB;
  std::string expr =
      regular ? tev_regular_op(op, bias, scale, tev_byte_arg(range, argA, true, a), tev_byte_arg(range, argB, true, b),
                               tev_byte_arg(range, argC, true, c), d, "vec3f"sv)
              : tev_op(op, bias, scale, overflow(argA, a), overflow(argB, b), overflow(argC, c), d, "vec3(0)"sv,
                       "vec3f"sv);
"""),
     ("static std::string tev_alpha_op(GXTevOp op, GXTevBias bias, GXTevScale scale, bool clamp,\n"
      "                                std::string_view a, std::string_view b, std::string_view c, std::string_view d,\n"
      "                                std::string_view colorA, std::string_view colorB) {\n"
      "  const auto scalarOverflow = [](std::string_view reg) { return fmt::format(\"tev_overflow_f32({})\", reg); };\n"
      "  std::string expr;\n",
      """static std::string tev_alpha_op(const TevRange& range, const TevStage& stage, const std::string& a,
                                const std::string& b, const std::string& c, const std::string& d,
                                std::string_view colorA, std::string_view colorB) {
  const auto op = stage.alphaOp.op;
  const auto bias = stage.alphaOp.bias;
  const auto scale = stage.alphaOp.scale;
  const bool clamp = stage.alphaOp.clamp;
  const auto scalarOverflow = [](std::string_view reg) { return fmt::format("tev_overflow_f32({})", reg); };
  std::string expr;
  if (op == GX_TEV_ADD || op == GX_TEV_SUB) {
    expr = tev_regular_op(op, bias, scale, tev_byte_arg(range, tev_alpha_arg(stage.alphaPass.a), false, a),
                          tev_byte_arg(range, tev_alpha_arg(stage.alphaPass.b), false, b),
                          tev_byte_arg(range, tev_alpha_arg(stage.alphaPass.c), false, c), d, "f32"sv);
  } else
"""),
     # -- the stages
     ("  static std::array regName{\"prev\"sv, \"tevreg0\"sv, \"tevreg1\"sv, \"tevreg2\"sv};\n",
      "  static std::array regName{\"prev\"sv, \"tevreg0\"sv, \"tevreg1\"sv, \"tevreg2\"sv};\n"
      "  TevRange range;\n"
      "  for (size_t i = 0; i < range.uniformRgb.size(); ++i) {\n"
      "    range.uniformRgb[i] = range.uniformAlpha[i] = info.loadsTevRegRgb.test(i) || info.loadsTevRegAlpha.test(i);\n"
      "  }\n"),
     ("      std::string op = tev_color_op(\n"
      "          stage.colorOp.op, stage.colorOp.bias, stage.colorOp.scale, stage.colorOp.clamp, colorA, colorB,\n"
      "          color_arg_reg(",
      "      std::string op = tev_color_op(\n          range, stage, colorA, colorB, color_arg_reg("),
     ("      fragmentFn += fmt::format(\"\\n    {0} = vec4f({1}, {0}.a);\", outReg, op);\n",
      "      fragmentFn += fmt::format(\"\\n    {0} = vec4f({1}, {0}.a);\", outReg, op);\n"
      "      range.uniformRgb[stage.colorOp.outReg] = false;\n"
      "      range.unitRgb[stage.colorOp.outReg] = stage.colorOp.clamp;\n"),
     ("          stage.alphaOp.op, stage.alphaOp.bias, stage.alphaOp.scale, stage.alphaOp.clamp,\n          alpha_arg_reg(",
      "          range, stage,\n          alpha_arg_reg("),
     ("      fragmentFn += fmt::format(\"\\n    {0}.a = {1};\", outReg, op);\n",
      "      fragmentFn += fmt::format(\"\\n    {0}.a = {1};\", outReg, op);\n"
      "      range.uniformAlpha[stage.alphaOp.outReg] = false;\n"
      "      range.unitAlpha[stage.alphaOp.outReg] = stage.alphaOp.clamp;\n"),
     ("  {\n    const auto& lastStage = config.tevStages[config.tevStageCount - 1];\n",
      "  bool outputUnit = false;  // the result cannot leave 0..1: nothing to wrap at the end\n"
      "  if (config.tevStageCount > 0) {\n    const auto& lastStage = config.tevStages[config.tevStageCount - 1];\n"
      "    outputUnit = range.unitRgb[lastStage.colorOp.outReg] && range.unitAlpha[lastStage.alphaOp.outReg];\n"),
     ("  fragmentFn += \"\\n    prev = tev_overflow_vec4f(prev);\";\n",
      "  if (!outputUnit) {\n    fragmentFn += \"\\n    prev = tev_overflow_vec4f(prev);\";\n  }\n"),
     ("    uniBufAttrs += \"\\n    tevprev: vec4f,\";\n",
      "    uniBufAttrs += \"\\n    tevprev: vec4f,\\n    tevprev_byte: vec4f,\";\n"),
     ("      uniBufAttrs += fmt::format(\"\\n    tevreg{}: vec4f,\", i - 1);\n",
      "      uniBufAttrs += fmt::format(\"\\n    tevreg{0}: vec4f,\\n    tevreg{0}_byte: vec4f,\", i - 1);\n"),
     # -- texture coordinates
     ("\"vec2f(ind{0}_sample_fixed) / (ubuf.tex{2}_size_bias.xy * 128.0), ubuf.tex{2}_size_bias.z).abg);\"",
      "\"vec2f(ind{0}_sample_fixed) * ubuf.tex{2}_size_bias.xy, ubuf.tex{2}_size_bias.z).abg);\""),
     ("var ind{0}_uv = vec2f(t_TexCoord) / (ubuf.tex{1}_size_bias.xy * 128.0);",
      "var ind{0}_uv = vec2f(t_TexCoord) * ubuf.tex{1}_size_bias.xy;"),
     ("      const auto fixedUv = fixed_texcoord_name(static_cast<u32>(textureDependency.texCoordId));\n"
      "      uvIn = fmt::format(\"vec2f(tev_s24_fixed_vec2i({0})) / (ubuf.tex{1}_size_bias.xy * 128.0)\", fixedUv,\n"
      "                         textureDependency.texMapId);\n",
      "      uvIn = fmt::format(\"tev_fixed_uv(tex{0}_uv * ubuf.texcoord{0}_scale.xy * 128.0) * ubuf.tex{1}_size_bias.xy\",\n"
      "                         textureDependency.texCoordId, textureDependency.texMapId);\n"),
     # -- helpers
     ("static constexpr std::string_view kArrayStartUniformType =\n",
      '''// rint(x * m) for |x * m| < 2^22: the uniform holds 1.5 * 2^23. As a constant in the text, uam's optimizer cancels it out
// ((x * m + C) - C = x * m) and nothing is rounded.
static std::string tev_helpers() {
  std::string out;
  for (const auto type : {"f32"sv, "vec2f"sv, "vec3f"sv}) {
#if defined(AURORA_GFX_DEKO3D)
    constexpr auto rint = "(x * m + ubuf.rint_bias.x) - ubuf.rint_bias.x"sv;
#else
    // A PC's shader compiler cancels even the uniform out. shaderc/console_wgsl.py puts the console's form back.
    constexpr auto rint = "round(x * m)"sv;
#endif
    out += fmt::format("fn tev_rint_{0}(x: {0}, m: f32) -> {0} {{\\n  return {1};\\n}}\\n", type, rint);
    if (type == "vec2f"sv) {
      continue;
    }
    out += fmt::format(R"""(fn tev_floor256_{0}(n: {0}) -> {0} {{
  return tev_rint_{0}(n - 127.5, 0.00390625);
}}
fn tev_half_{0}(n: {0}) -> {0} {{
  return tev_rint_{0}(n - 0.5, 0.5);
}}
fn tev_unit_{0}(x: {0}) -> {0} {{
  return tev_rint_{0}(x, 255.0);
}}
fn tev_wrap_{0}(x: {0}) -> {0} {{
  let n = tev_rint_{0}(x, 255.0);
  return n - tev_floor256_{0}(n) * 256.0;
}}
fn tev_lerp_{0}(a: {0}, b: {0}, c: {0}, d: {0}, bias: f32, scale: f32, add: f32, sign: f32) -> {0} {{
  let k = tev_rint_{0}(c, 1.00392156862745);
  return (d + bias) * scale + tev_floor256_{0}(((b - a) * k + a * 256.0) * scale + add) * sign;
}}
)""", type);
  }
  out += R"""(fn tev_fixed_uv(v: vec2f) -> vec2f {
  let t = trunc(v);
  return t - tev_rint_vec2f(t, 5.9604644775390625e-8) * 16777216.0;
}
)""";
  return out;
}

static constexpr std::string_view kArrayStartUniformType =
'''),
     # The end of the argument list stays as it is: the toolkit's integrate-deko.py looks for it.
     ("fragmentFnPre, vtxXfrAttrsPre, uniformPre, fragmentReturnType,",
      "fragmentFnPre, vtxXfrAttrsPre, tev_helpers() + \"\\n\" + uniformPre, fragmentReturnType,"))
# A copy followed by a clear first made a duplicate of the picture (939x528, seven a frame in the menu, 28 in Basketball) and read that. The copy
# is encoded after its pass has ended and before the pass that clears begins, so it can read the picture itself, as copies
# without a clear always did.
edit("gfx/common.cpp", "no duplicate of the picture",
     ("  prevPass.snapshotColorResolveSource =\n      !gx::is_depth_format(resolveFormat) && (clearColor || clearAlpha || clearDepth);\n",
      "  prevPass.snapshotColorResolveSource = false;  // no duplicate of the picture is needed (edits_tev.py)\n"))
# the integer helpers of the regular operations are gone from the text; the wrap functions stay for the compares
p = LIB / "gx/shader.cpp"
s = p.read_bytes().decode("utf8")
nl = "\r\n" if "\r\n" in s else "\n"
s = s.replace("\r\n", "\n")
a, b = s.find("fn tev_regular_i32("), s.find("{8}\n\nstruct Uniform {{")
if a >= 0:
    s = s[:a] + s[b:]
    for name in ("tev_bias_i32", "tev_scale_index"):
        i = s.index(f"static std::string {name}(")
        j = s.index("\n}\n", i) + 3
        s = s[:i] + s[j:].lstrip("\n")
    p.write_bytes(s.replace("\n", nl).encode("utf8"))
print("colour stages in exact floats")
