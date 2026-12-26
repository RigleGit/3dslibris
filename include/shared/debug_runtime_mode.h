#pragma once

namespace debug_runtime {

// Build-time switch for diagnosing the software path without changing prefs.
inline bool DisableFixedLayoutGpuRenderer() {
#ifdef DSLIBRIS_DISABLE_FIXED_LAYOUT_GPU
  return true;
#else
  return false;
#endif
}

inline bool DisableReflowPageResidency() {
#if defined(DSLIBRIS_REFLOW_FULL_CACHE) || defined(DSLIBRIS_EPUB_FULL_CACHE)
  return true;
#else
  return false;
#endif
}

inline bool BrowserWarmupDisabled() { return false; }

inline bool ForceSynchronousMuPdfRender() { return true; }

} // namespace debug_runtime
