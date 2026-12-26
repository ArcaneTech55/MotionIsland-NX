"""v1.9: changes to the staged runtime, both games."""
from pathlib import Path

from edits_18 import _change


def _no_missing_draws(tree):
    """A draw whose pipeline was not ready was left out until it was: a surface was missing for some frames and then
    popped in. Most pipelines that are not there yet only have to be put together from a finished shader, which takes
    milliseconds. The frame now waits for them, 30 ms at most in one frame and once for each pipeline; what takes longer,
    a shader never seen before, is left out as before, so the game is not held up by it."""
    gfx = Path(tree) / "aurora-main/lib/gfx"
    _change(gfx / "pipeline_cache.hpp", [
        ("bool try_pipeline(PipelineRef ref, wgpu::RenderPipeline& pipeline);\n",
         "bool try_pipeline(PipelineRef ref, wgpu::RenderPipeline& pipeline);\n"
         "// For a pipeline that is not ready: waits for it, but only for a moment in each frame, and once for each pipeline.\n"
         "bool wait_pipeline_briefly(PipelineRef ref, wgpu::RenderPipeline& pipeline);\n"),
    ], "wait_pipeline_briefly")
    _change(gfx / "pipeline_cache.cpp", [
        ('#if defined(AURORA_PLATFORM_SWITCH) || defined(__SWITCH__)\nextern "C" void KartPadPumpAudioHook() __attribute__((weak));\n#endif\n',
         '''bool wait_pipeline_briefly(PipelineRef ref, wgpu::RenderPipeline& pipeline) {
  using Clock = std::chrono::steady_clock;
  constexpr auto kMost = std::chrono::milliseconds(30);
  std::unique_lock lock{g_pipelineMutex};
  // All under g_pipelineMutex.
  static uint32_t frame = UINT32_MAX;
  static Clock::duration left = kMost;
  static absl::flat_hash_set<PipelineRef> late;
  static uint32_t waited = 0, missed = 0;
  if (!g_pipelines.contains(ref)) {
    if (!g_pendingPipelines.contains(ref) || late.contains(ref)) return false;
    if (const uint32_t now = current_frame(); now != frame) frame = now, left = kMost;
    if (left <= Clock::duration::zero()) return false;
    if (promote_pending_pipeline_for_wait(ref)) g_pipelineCv.notify_all();
    const auto start = Clock::now();
    g_pipelineCv.wait_for(lock, left, [ref] {
      return g_pipelines.contains(ref) || !g_pendingPipelines.contains(ref) || g_pipelineThreadEnd;
    });
    left -= Clock::now() - start;
    g_pipelineCv.notify_all();  // a call meant for a compiler thread may have woken this one
    const bool ready = g_pipelines.contains(ref);
    if (!ready) late.insert(ref);
    if (const uint32_t n = ready ? ++waited : ++missed; n <= 40)
      std::fprintf(stderr, "[pipeline] %016llx %s after %.1f ms\\n", static_cast<unsigned long long>(ref),
                   ready ? "ready" : "not ready, left out for now",
                   std::chrono::duration<double, std::milli>(Clock::now() - start).count());
  }
  const auto it = g_pipelines.find(ref);
  if (it == g_pipelines.end()) return false;
  pipeline = it->second.pipeline;
  return true;
}

#if defined(AURORA_PLATFORM_SWITCH) || defined(__SWITCH__)
extern "C" void KartPadPumpAudioHook() __attribute__((weak));
#endif
'''),
    ], "wait_pipeline_briefly")
    _change(gfx / "common.cpp", [
        ("    pipelineReady = try_pipeline(ref, pipeline);\n",
         "    pipelineReady = try_pipeline(ref, pipeline) || wait_pipeline_briefly(ref, pipeline);\n"),
    ], "wait_pipeline_briefly")


def apply_tree(tree):
    _no_missing_draws(tree)


def apply(ws):
    apply_tree(Path(ws) / "build/wiicompiled-fpscr")
