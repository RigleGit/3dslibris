#include "app/reader_controller.h"
#include "reader/image_viewer_session.h"
#include "reader/image_view_utils.h"
#include "app/app.h"
#include "app/screen_idle_controller.h"
#include "book/book.h"
#include "book/page.h"
#include "formats/common/fixed_layout_blit_utils.h"
#include "formats/common/fixed_layout_screen_constants.h"
#include "reader/book_page_nav.h"
#include "reader/reader_control_scheme.h"
#include "settings/prefs.h"
#include "shared/debug_log.h"
#include "shared/string_utils.h"
#include "shared/orientation_utils.h"
#include "shared/touch_map_utils.h"
#include "shared/text_unicode_utils.h"
#include "ui/text.h"
#include <algorithm>
#include <cmath>
#include <new>
#include "shared/book_ext_utils.h"

namespace {
// Preserve reader text state, since closing the viewer must not change layout.
struct TextState {
  Text *text;
  int size, style, bottom;
  bool wrap;
  explicit TextState(Text *t)
      : text(t), size(t->GetPixelSize()), style(t->GetStyle()),
        bottom(t->margin.bottom), wrap(t->IsAutoWrapEnabled()) {
    t->margin.bottom = 0;
    t->SetStyle(TEXT_STYLE_BROWSER);
    t->SetPixelSize(10);
    t->SetAutoWrapEnabled(false);
  }
  ~TextState() {
    text->SetAutoWrapEnabled(wrap);
    text->SetPixelSize(size);
    text->SetStyle(style);
    text->margin.bottom = bottom;
  }
};
void Blit(Text *ts, u16 *screen, int height, int x, int y, int w, int h,
          const raster_image::Bitmap &bitmap, int cx, int cy, int cw, int ch,
          bool quality, int quarter_turns = 0) {
  fixed_layout_blit_utils::BlitRgb565BitmapScaledCrop(
      ts, screen, height, x, y, w, h, bitmap.pixels.get(), bitmap.PixelCount(),
      bitmap.width, bitmap.height, cx, cy, cw, ch, quality, quarter_turns);
}

// Browser labels use a fixed 12px font with a 14px line height. Leave room
// for two lines, descenders and padding inside the rounded button border,
// regardless of the book's current font size.
const int kControlHeight = 44;
const int kControlGap = 4;
const int kControlFooter = 6 + 2 * kControlHeight + kControlGap;
const size_t kSourceCacheMaxBytes = 1024u * 1024u;

// Reserve the same footer in the decoder's preview buffer and in the draw path.
// Two rows of buttons fit both the 240px portrait and 320px landscape panel.
pdf_view_utils::PreviewLayout OverviewLayout(const ReaderImageViewerSession &s,
                                             int width, int height) {
  const auto size=image_view::VirtualSize(s.image.original_width,s.image.original_height,s.quarter_turns);
  return pdf_view_utils::ComputePreviewLayoutInBounds(
      size.width, size.height, 6, 6, width - 12,
      height - kControlFooter - 36);
}

void LayoutControls(ReaderImageViewerSession &s, int width, int height) {
  const int button_width = (width - 24) / 4;
  for (int i = 0; i < ReaderImageViewerSession::ControlCount; ++i) {
    Button &button = s.controls[i];
    button.Move(6 + (i % 4) * (button_width + kControlGap),
                height - kControlFooter + (i / 4) * (kControlHeight + kControlGap));
    button.Resize(button_width, kControlHeight);
    button.SetEnabled((i >= ReaderImageViewerSession::Back && i <= ReaderImageViewerSession::Settings) ||
                      (s.HasImage() && !s.loading && !s.suspended));
  }
  s.controls[ReaderImageViewerSession::ZoomIn].SetEnabled(
      s.controls[ReaderImageViewerSession::ZoomIn].IsEnabled() &&
      s.viewport.zoom_index < s.viewport.max_zoom_index);
  s.controls[ReaderImageViewerSession::ZoomOut].SetEnabled(
      s.controls[ReaderImageViewerSession::ZoomOut].IsEnabled() &&
      s.viewport.zoom_index > 2);
}

float FitScale(int width,int height,int screen_width,int screen_height) {
  return width>0 && height>0 ? std::min((float)screen_width/width,(float)screen_height/height) : 0;
}
image_view::Size RequiredSourceSize(const ReaderImageViewerSession &s,int width,
                                    int height,int screen_width,int screen_height,int zoom) {
  const float fit=s.zoom_fit_scale>0 ? s.zoom_fit_scale : FitScale(width,height,screen_width,screen_height);
  const float scale=std::min(1.0f,fit*pdf_view_utils::ZoomForIndex(zoom));
  return {std::max(1,(int)std::ceil(width*scale)),std::max(1,(int)std::ceil(height*scale))};
}
pdf_view_utils::NormalizedRect SourceViewport(const ReaderImageViewerSession &s,
                                                int width,int height) {
  const float scale=s.zoom_fit_scale*pdf_view_utils::ZoomForIndex(s.viewport.zoom_index);
  if(scale<=0 || s.image.original_width<=0 || s.image.original_height<=0) return {0,0,1,1};
  const float w=std::min(1.f,width/(s.image.original_width*scale));
  const float h=std::min(1.f,height/(s.image.original_height*scale));
  const float cx=std::max(w/2,std::min(1-w/2,s.viewport.center_x));
  const float cy=std::max(h/2,std::min(1-h/2,s.viewport.center_y));
  return {cx-w/2,cy-h/2,w,h};
}

void DrawViewerStatus(Text *ts, const char *message, int width, int height) {
  // Status/error messages get two bounded lines above the controls. Button
  // labels use Button's own UTF-8 clipping, like the other menus.
  for (int line = 0; line < 2 && *message; ++line) {
    const u8 count = ts->GetCharCountInsideWidth(message, TEXT_STYLE_BROWSER,
                                                 (u8)std::min(255, width - 12));
    const size_t bytes =
        text_unicode_utils::Utf8BytesForDisplayChars(message, count);
    if (!bytes)
      break;
    ts->SetPen(6, height - kControlFooter - 18 + line * 12);
    ts->PrintString(std::string(message, bytes).c_str());
    message += bytes;
  }
}
} // namespace

bool ReaderController::ImageViewerValid() const {
  if (!image_viewer_)
    return false;
  const ReaderImageViewerSession &s = *image_viewer_;
  Book *book = app_.GetCurrentBook();
  if (!book || book != s.book || !book->GetPage())
    return false;
  const Page *page = book->GetPage();
  return s.token + 1 < (unsigned)page->length &&
         page->buf[s.token] == TEXT_IMAGE &&
         page->buf[s.token + 1] == s.image_id &&
         book->GetOpenSessionId() == s.session &&
         book->GetLayoutRevision() == s.revision &&
         book->GetPageCount() == s.pages &&
         (unsigned)book->GetPosition() == s.page &&
         !book->IsAsyncReflowOpenPending() && !app_.BookNeedsRelayout(book);
}

void ReaderController::InvalidateImageViewer() {
  if (!image_viewer_)
    return;
  Book *book = app_.GetCurrentBook();
  if (book && book == image_viewer_->book) {
    book->ClearFocusedInlineLink();
    book->ResetReadingPaceEstimate();
  }
  app_.SetInlineLinkFocusActive(false);
  app_.SetInlineLinkHoldArmed(false);
  app_.SetInlineLinkHoldConsumed(true);
  image_viewer_.reset();
}

void ReaderController::SuspendImageViewer() {
  if (!image_viewer_)
    return;
  ReaderImageViewerSession &s = *image_viewer_;
  s.image = raster_image::Bitmap();
  s.preview = raster_image::Bitmap();
  s.source.clear();
  s.preview_ready = false;
  s.preview_viewport_valid = false;
  s.gpu_reset_pending = true; // APT hook: no texture deletion or GPU waits here.
  s.panel_dirty = true;
  s.suspended = true;
  s.loading = true;
  s.dirty = true;
  s.wait_release = true;
  s.viewport.interaction_active = false;
  s.touch_panning = false;
}

void ReaderController::OpenImageViewer() {
  Book *book = app_.GetCurrentBook();
  if (!book ||
      (!HasExtCI(book->GetFileName(), ".epub") && !book->IsMobiFile() &&
       !book_ext_utils::IsFb2Family(book->GetFileName())) ||
      !book->GetPageCount() || book->IsAsyncReflowOpenPending() ||
      app_.ShouldAbortWork() || app_.BookNeedsRelayout(book))
    return;
  if (book->GetPosition() >= book->GetPageCount())
    return;
  Page *page = book->GetPage();
  if (!page)
    return;
  const auto &items = page->GetRenderedSelectables();
  const int selected = book->GetFocusedInlineLinkIndex();
  if (selected < 0 || selected >= (int)items.size() ||
      items[selected].kind != Page::IMAGE)
    return;
  const auto target = items[selected];
  InvalidateSearch(false);
  image_viewer_.reset(new (std::nothrow) ReaderImageViewerSession);
  if (!image_viewer_) {
    app_.PrintStatus("Image viewer memory unavailable");
    return;
  }
  ReaderImageViewerSession &s = *image_viewer_;
  s.book = book;
  s.session = book->GetOpenSessionId();
  s.revision = book->GetLayoutRevision();
  s.pages = book->GetPageCount();
  s.page = book->GetPosition();
  s.selection = selected;
  s.token = target.token_offset;
  s.image_id = target.image_id;
  s.viewport.max_zoom_index = 6;
  static const char *labels[] = {"zoom+", "zoom-", "fit", "back",
                                "lib", "prefs", "rot <", "rot >"};
  static const char *keys[] = {"(A)", "(B)", "(X)", "(Y)",
                              "(ST)", "(SEL)", "(L)", "(R)"};
  for (int i = 0; i < ReaderImageViewerSession::ControlCount; ++i) {
    s.controls[i].Init(app_.ts.get());
    s.controls[i].SetStyle(BUTTON_STYLE_SETTING);
    s.controls[i].SetIcon(UI_BUTTON_ICON_NONE);
    s.controls[i].Label(labels[i]);
    s.controls[i].SetLabel2(keys[i]);
  }
  app_.ResetPageRepeat();
  app_.SetMode(AppMode::ImageViewer);
  // Loading starts on the next frame, after the indication is presented.
  DrawImageViewer();
}

bool ReaderController::LoadImageViewer(int zoom) {
  if (!ImageViewerValid() || app_.ShouldAbortWork())
    return false;
  ReaderImageViewerSession &s = *image_viewer_;
  s.loading = true;
  s.message = "Loading image...";
  DrawImageViewer();
  app_.PresentIfDirty();
  if (app_.ShouldAbortWork() || !ImageViewerValid())
    return false;
  const uint64_t started = osGetTime();
  const bool read = !s.source.empty() ||
      s.book->ReadInlineImageSource(s.image_id, &s.source);
  if (!read) s.source.clear();
  const uint64_t read_ms = osGetTime() - started;
  const auto physical = fixed_layout_screen::TargetDims(app_.reader_layout.orientation, true);
  const auto target = image_view::VirtualSize(physical.width,physical.height,s.quarter_turns);
  int width = s.image.original_width, height = s.image.original_height;
  InlineImageMetadata metadata{};
  if ((width <= 0 || height <= 0) &&
      s.book->GetInlineImageMetadata(s.image_id, &metadata)) {
    width = metadata.width;
    height = metadata.height;
  }
  // If probing failed, decode at least the requested screen resolution. The
  // decoder still validates its own original dimensions and allocation bounds.
  const auto required =
      width > 0 && height > 0
          ? RequiredSourceSize(s,width,height,physical.width,physical.height,zoom)
          : image_view::Size{target.width * 4, target.height * 4};
  const char *error = "Image unavailable (resource/memory limit)";
  const bool decoded =
      read && !app_.ShouldAbortWork() &&
      raster_image::Decode(s.source.data(),s.source.size(),required.width, required.height,
                           app_.ts->GetBgColor(), &s.image, &error);
  const size_t source_bytes = s.source.size();
  // Cache one compressed resource only while this viewer/session is valid.
  // Larger images remain readable without retaining their input between zooms.
  if (source_bytes > kSourceCacheMaxBytes) s.source.clear();
  s.loading = false;
  s.suspended = false;
  if (decoded) {
    if(s.zoom_fit_scale<=0) s.zoom_fit_scale=FitScale(s.image.original_width,s.image.original_height,physical.width,physical.height);
    s.gpu.Reset();
    s.gpu_reset_pending = false;
    s.gpu_draw_failed = false;
    ++s.image_generation;
    s.viewport.zoom_index = zoom;
    s.message.clear();
    if (!s.preview.pixels) {
      const auto preview = image_view::RequiredSize(s.image.original_width,
          s.image.original_height,320,320,2);
      if (s.preview.Allocate(std::max(1, preview.width),
                             std::max(1, preview.height))) {
        // The first filtered overview draw populates this compact buffer.
        s.preview_ready = false;
      }
    }
  } else
    s.message = error ? error : "Image load failed";
  s.dirty = true;
  DBG_LOGF(&app_,
           "IMAGE load ok=%d read_ms=%llu decode_ms=%llu bytes=%lu "
           "bitmap_bytes=%lu decoder_peak=%lu zoom=%d",
           decoded ? 1 : 0, (unsigned long long)read_ms,
           (unsigned long long)(osGetTime() - started - read_ms),
           (unsigned long)source_bytes,
           (unsigned long)(s.image.pixels ? s.image.PixelCount() * sizeof(u16) : 0),
           (unsigned long)s.image.decoder_peak, zoom);
  return decoded;
}

bool ReaderController::RestoreImageViewerBitmap(bool refresh) {
  if (!ImageViewerValid() || app_.ShouldAbortWork())
    return false;
  ReaderImageViewerSession &s = *image_viewer_;
  if (s.image.pixels && !refresh)
    return true;
  const uint64_t started = osGetTime();
  const bool read = !s.source.empty() ||
      s.book->ReadInlineImageSource(s.image_id, &s.source);
  const char *error = "Image unavailable (resource/memory limit)";
  const bool decoded = read && raster_image::Decode(
      s.source.data(), s.source.size(), s.image.width, s.image.height,
      app_.ts->GetBgColor(), &s.image, &error);
  if (s.source.size() > kSourceCacheMaxBytes)
    s.source.clear();
  if (!decoded)
    s.message = error ? error : "Image recovery failed";
  (void)started;
  DBG_LOGF(&app_, "IMAGE recover_cpu ok=%d ms=%llu bitmap_bytes=%lu",
           decoded ? 1 : 0, (unsigned long long)(osGetTime() - started),
           (unsigned long)(s.image.pixels ? s.image.PixelCount() * sizeof(u16) : 0));
  return decoded;
}

void ReaderController::CloseImageViewer() {
  Book *book = app_.GetCurrentBook();
  const bool valid = ImageViewerValid();
  const int selected = valid ? image_viewer_->selection : -1;
  InvalidateImageViewer();
  if (!book) {
    app_.ShowLibraryView();
    return;
  }
  book->ResetReadingPaceEstimate();
  book->SetFocusedInlineLinkIndex(selected);
  app_.SetInlineLinkFocusActive(selected >= 0);
  app_.SetInlineLinkHoldArmed(false);
  app_.SetInlineLinkHoldConsumed(true);
  app_.ResetPageRepeat();
  app_.ShowCurrentBookView();
  book_nav::DrawPage(book, app_.ts.get());
}

void ReaderController::DrawImageViewer() {
  if (!ImageViewerValid() || app_.ShouldAbortWork())
    return;
  ReaderImageViewerSession &s = *image_viewer_;
  if (s.gpu_reset_pending) {
    s.gpu.Reset();
    s.gpu_reset_pending = false;
  }
  Text *ts = app_.ts.get();
  const uint64_t started = osGetTime();
  const bool orientation_changed =
      ts->GetOrientation() != app_.reader_layout.orientation;
  if (orientation_changed)
    app_.ApplyRenderOrientation(app_.reader_layout.orientation);
  TextState saved(ts);
  const auto top =
      fixed_layout_screen::TargetDims(app_.reader_layout.orientation, true);
  const auto virtual_top=image_view::VirtualSize(top.width,top.height,s.quarter_turns);
  if(s.HasImage() && s.zoom_fit_scale<=0)
    s.zoom_fit_scale=FitScale(s.image.original_width,s.image.original_height,top.width,top.height);
  const auto bottom =
      fixed_layout_screen::TargetDims(app_.reader_layout.orientation, false);
  const bool background_changed = s.panel_orientation >= 0 &&
      s.panel_bg != ts->GetBgColor();
  if (s.HasImage() && !s.loading && !s.suspended) {
    if (background_changed && RestoreImageViewerBitmap(true)) {
      ++s.image_generation;
      s.gpu.Reset();
      s.gpu_draw_failed = false;
      s.preview_ready = false;
      s.preview_viewport_valid = false;
    }
  }

  const char *status = s.loading           ? "Loading image..."
                       : s.message.empty() ? "move: D-pad, Circle Pad / stylus"
                                           : s.message.c_str();
  const bool enabled = s.HasImage() && !s.loading && !s.suspended;
  const bool redraw_panel =
      s.panel_dirty || orientation_changed ||
      s.panel_orientation != app_.reader_layout.orientation ||
      s.panel_zoom != s.viewport.zoom_index || s.panel_enabled != enabled ||
      s.panel_status != status || s.panel_fg != ts->GetFgColor() ||
      s.panel_bg != ts->GetBgColor() || ts->screenright_dirty ||
      (s.preview_viewport_valid &&
       s.preview_expected_generation != ts->screenright_cache_generation);
  if (!s.HasImage()) {
    ts->SetScreen(ts->screenleft);
    ts->ClearScreen();
  }
  ts->SetScreen(ts->screenright);
  if (redraw_panel) {
    s.preview_viewport_valid = false;
    ts->ClearScreen();
    LayoutControls(s, bottom.width, bottom.height);
  }
  if (s.HasImage()) {
    const auto rect=SourceViewport(s,virtual_top.width,virtual_top.height);
    s.viewport.center_x = rect.left + rect.width / 2;
    s.viewport.center_y = rect.top + rect.height / 2;
    const int cx =
        std::min(s.image.width - 1, (int)(rect.left * s.image.width));
    const int cy =
        std::min(s.image.height - 1, (int)(rect.top * s.image.height));
    const int cw =
        std::max(1, std::min(s.image.width - cx,
                             (int)(rect.width * s.image.width + 0.5f)));
    const int ch =
        std::max(1, std::min(s.image.height - cy,
                             (int)(rect.height * s.image.height + 0.5f)));
    // Preserve absolute image scale across turns, including letterboxing. X
    // alone chooses a new fit scale for the current angle.
    const float scale=s.zoom_fit_scale*pdf_view_utils::ZoomForIndex(s.viewport.zoom_index);
    const int draw_width=std::min(virtual_top.width,std::max(1,(int)(s.image.original_width*rect.width*scale+.5f)));
    const int draw_height=std::min(virtual_top.height,std::max(1,(int)(s.image.original_height*rect.height*scale+.5f)));
    const pdf_view_utils::PreviewLayout placement={(virtual_top.width-draw_width)/2,
        (virtual_top.height-draw_height)/2,draw_width,draw_height};
    const bool try_gpu = !s.loading && !s.suspended && !s.gpu_draw_failed;
    const bool gpu_drawn = try_gpu &&
        s.gpu.Upload(ts, s.image.pixels.get(), s.image.PixelCount(),
                     s.image.width, s.image.height, s.image.width,
                     s.image_generation) &&
        fixed_layout_gpu::Queue(ts, s.gpu, {0, 0, 1, 1},
                                {rect.left, rect.top, rect.width, rect.height},
                                {(float)placement.x, (float)placement.y,
                                 (float)placement.width,
                                 (float)placement.height},s.quarter_turns);
    if (!gpu_drawn && try_gpu) {
      s.gpu.Reset();
      s.gpu_draw_failed = true;
      if (!RestoreImageViewerBitmap()) {
        // Keep exit/navigation responsive and report the failed recovery on
        // the next frame; the rejected generation is never decoded every pan.
        s.panel_dirty = s.dirty = true;
        return;
      }
    }
    if (!gpu_drawn && s.image.pixels) {
      ts->SetScreen(ts->screenleft);
      ts->ClearScreen();
      const auto rotated=image_view::RotateLayout(placement,virtual_top.width,virtual_top.height,s.quarter_turns);
      Blit(ts, ts->screenleft, top.height, rotated.x, rotated.y,
           rotated.width, rotated.height, s.image, cx, cy, cw, ch,
           !s.viewport.interaction_active,s.quarter_turns);
    }
    ts->SetScreen(ts->screenright);
    s.overview = OverviewLayout(s, bottom.width, bottom.height);
    if(!s.preview.pixels && s.image.pixels) {
      const auto size=image_view::RequiredSize(s.image.original_width,s.image.original_height,320,320,2);
      s.preview.Allocate(size.width,size.height);
    }
    if(s.preview.pixels && !s.preview_ready && s.image.pixels) {
      fixed_layout_blit_utils::BlitRgb565SurfaceScaledCrop(s.preview.pixels.get(),
          s.preview.width,s.preview.width,s.preview.height,0,0,s.preview.width,s.preview.height,
          s.image.pixels.get(),s.image.PixelCount(),s.image.width,s.image.height,
          0,0,s.image.width,s.image.height,true);
      s.preview_ready=true;
    }
    if(s.preview.pixels && s.preview_ready) {
      if(s.preview_viewport_valid) {
        fixed_layout_preview_panel::ContentKey content{};
        content.pixels=s.preview.pixels.get();content.pixel_count=s.preview.PixelCount();
        content.screen=ts->screenright;content.stride=ts->BufferStride();
        content.bitmap_width=s.preview.width;content.bitmap_height=s.preview.height;
        content.screen_width=bottom.width;content.screen_height=bottom.height;
        content.quarter_turns=s.quarter_turns;
        content.layout={s.overview.x,s.overview.y,s.overview.width,s.overview.height};
        fixed_layout_preview_panel::RestoreBorder(ts,content,s.preview_viewport);
      } else Blit(ts,ts->screenright,bottom.height,s.overview.x,s.overview.y,
          s.overview.width,s.overview.height,s.preview,0,0,s.preview.width,s.preview.height,true,s.quarter_turns);
    } else if(s.image.pixels) Blit(ts,ts->screenright,bottom.height,s.overview.x,s.overview.y,
        s.overview.width,s.overview.height,s.image,0,0,s.image.width,s.image.height,true,s.quarter_turns);
    const auto preview_rect=image_view::RotateRect(rect,s.quarter_turns);
    ts->SetScreen(ts->screenright);
    ts->DrawRect(
        s.overview.x + (int)(preview_rect.left * s.overview.width),
        s.overview.y + (int)(preview_rect.top * s.overview.height),
        s.overview.x + (int)((preview_rect.left + preview_rect.width) * s.overview.width),
        s.overview.y + (int)((preview_rect.top + preview_rect.height) * s.overview.height),
        ts->GetFgColor());
    const int vx = s.overview.x + (int)(preview_rect.left * s.overview.width);
    const int vy = s.overview.y + (int)(preview_rect.top * s.overview.height);
    s.preview_viewport = {
        vx, vy,
        s.overview.x + (int)((preview_rect.left + preview_rect.width) * s.overview.width) - vx,
        s.overview.y + (int)((preview_rect.top + preview_rect.height) * s.overview.height) -
            vy};
    s.preview_viewport_valid = s.preview.pixels && s.preview_ready;
    s.preview_expected_generation = ts->screenright_cache_generation + 1;
    if (gpu_drawn && s.preview_ready && s.preview.pixels)
      s.image.pixels.reset();
  }
  ts->SetScreen(ts->screenright);
  if (redraw_panel) {
    DrawViewerStatus(ts, status, bottom.width, bottom.height);
    for (int i = 0; i < ReaderImageViewerSession::ControlCount; ++i)
      s.controls[i].Draw(false);
    s.panel_orientation = app_.reader_layout.orientation;
    s.panel_zoom = s.viewport.zoom_index;
    s.panel_enabled = enabled;
    s.panel_status = status;
    s.panel_fg = ts->GetFgColor();
    s.panel_bg = ts->GetBgColor();
    s.panel_dirty = false;
  }
  s.dirty = false;
  DBG_LOGF(&app_,
           "IMAGE draw ms=%llu quality=%d zoom=%d bitmap_bytes=%lu "
           "preview_bytes=%lu",
           (unsigned long long)(osGetTime() - started),
           s.viewport.interaction_active ? 0 : 1, s.viewport.zoom_index,
           (unsigned long)(s.image.pixels ? s.image.PixelCount() * sizeof(u16) : 0),
           (unsigned long)(s.preview.PixelCount() * sizeof(u16)));
}

void ReaderController::RunImageViewerFrame(const FrameInput &input) {
  if (app_.ShouldAbortWork())
    return;
  if (!ImageViewerValid()) {
    CloseImageViewer();
    return;
  }
  ReaderImageViewerSession &s = *image_viewer_;
  if (s.wait_release) {
    if (input.keys_held == 0)
      s.wait_release = false;
    return;
  }
  const u32 keys = input.keys_down, held = input.keys_held;
  const auto touch = input.MapTouch(app_.reader_layout.orientation);
  int control = -1;
  if (keys & KEY_TOUCH) {
    // A gesture belongs either to a button or to the overview from its start.
    // Holding a button, or dragging into the overview from outside, cannot pan.
    s.touch_panning = false;
    for (int i = 0; i < ReaderImageViewerSession::ControlCount; ++i) {
      if (s.controls[i].EnclosesPoint(touch.x, touch.y)) {
        if (s.controls[i].IsEnabled())
          control = i;
        break;
      }
    }
    if (control < 0 && s.HasImage() && touch.x >= s.overview.x &&
        touch.x < s.overview.x + s.overview.width && touch.y >= s.overview.y &&
        touch.y < s.overview.y + s.overview.height)
      s.touch_panning = true;
  } else if (!(held & KEY_TOUCH))
    s.touch_panning = false;
  const bool landscape =
      orientation_utils::IsLandscape(app_.reader_layout.orientation);
  const u32 dpad_exit = FocusHoldDpadKeys(
      SelectedControlScheme(app_.prefs.get(), landscape), landscape, app_.key);
  if ((keys & (app_.key.y | dpad_exit)) ||
      control == ReaderImageViewerSession::Back) {
    CloseImageViewer();
    return;
  }
  if ((keys & app_.key.start) || control == ReaderImageViewerSession::Library) {
    InvalidateImageViewer();
    app_.ShowLibraryView();
    return;
  }
  if ((keys & app_.key.select) ||
      control == ReaderImageViewerSession::Settings) {
    CloseImageViewer();
    app_.ShowSettingsView(true);
    return;
  }
  if (s.loading || s.suspended) {
    LoadImageViewer(s.viewport.zoom_index);
    s.dirty = true;
    if (app_.ShouldAbortWork())
      return;
  }
  if (!s.HasImage()) {
    if (s.dirty)
      DrawImageViewer();
    return;
  }
  const int old_turns=s.quarter_turns;
  if((keys&KEY_L) || control==ReaderImageViewerSession::RotateLeft)
    s.quarter_turns=(s.quarter_turns+3)&3;
  if((keys&KEY_R) || control==ReaderImageViewerSession::RotateRight)
    s.quarter_turns=(s.quarter_turns+1)&3;
  if(old_turns!=s.quarter_turns) {
    s.preview_viewport_valid=false;s.panel_dirty=s.dirty=true;
  }
  const float previous_fit=s.zoom_fit_scale;
  const bool fit_requested=(keys&app_.key.x) || control==ReaderImageViewerSession::Fit;
  int zoom = s.viewport.zoom_index;
  if ((keys & app_.key.a) || control == ReaderImageViewerSession::ZoomIn)
    zoom = std::min(s.viewport.max_zoom_index, zoom + 1);
  if ((keys & app_.key.b) || control == ReaderImageViewerSession::ZoomOut)
    zoom = std::max(2, zoom - 1);
  if (fit_requested) {
    const auto top=fixed_layout_screen::TargetDims(app_.reader_layout.orientation,true);
    const auto target=image_view::VirtualSize(top.width,top.height,s.quarter_turns);
    s.zoom_fit_scale=FitScale(s.image.original_width,s.image.original_height,target.width,target.height);
    zoom = 2;
    s.viewport.center_x = s.viewport.center_y = 0.5f;
    s.dirty = true;
  }
  if (zoom != s.viewport.zoom_index || old_turns!=s.quarter_turns || fit_requested) {
    const auto top = fixed_layout_screen::TargetDims(app_.reader_layout.orientation, true);
    const auto required=RequiredSourceSize(s,s.image.original_width,s.image.original_height,
                                            top.width,top.height,zoom);
    if (s.image.width >= required.width && s.image.height >= required.height) {
      s.viewport.zoom_index = zoom;
      s.message.clear();
    } else if(!LoadImageViewer(zoom) && fit_requested)
      s.zoom_fit_scale=previous_fit;
    s.dirty = true;
    if (app_.ShouldAbortWork())
      return;
  }
  circlePosition circle{};
  hidCircleRead(&circle);
  if (!screen_idle::AcceptsAnalogInput())
    circle.dx = circle.dy = 0; // sticks bypass the idle filter
  float x = std::abs(circle.dx) > 15 ? circle.dx * 0.0003f : 0;
  float y = std::abs(circle.dy) > 15 ? -circle.dy * 0.0003f : 0;
  const u32 dpad_pan = held & ~dpad_exit;
  if (dpad_pan & KEY_DLEFT)
    x -= 0.025f;
  if (dpad_pan & KEY_DRIGHT)
    x += 0.025f;
  if (dpad_pan & KEY_DUP)
    y -= 0.025f;
  if (dpad_pan & KEY_DDOWN)
    y += 0.025f;
  bool moving = x != 0 || y != 0;
  if ((held & KEY_TOUCH) && s.touch_panning) {
    const auto center=image_view::RotatePoint(
        std::max(0.0f,std::min(1.0f,(float)(touch.x-s.overview.x)/s.overview.width)),
        std::max(0.0f,std::min(1.0f,(float)(touch.y-s.overview.y)/s.overview.height)),
        (4-s.quarter_turns)&3);
    s.viewport.center_x=center.x;s.viewport.center_y=center.y;
    s.dirty = true;
    moving = true;
  } else if (moving) {
    float dx, dy;
    image_view::MapPan(app_.reader_layout.orientation, x, y, &dx, &dy);
    const auto delta=image_view::RotatePoint(.5f+dx,.5f+dy,(4-s.quarter_turns)&3);
    if (fixed_layout_viewport_utils::PanViewport(&s.viewport, delta.x-.5f, delta.y-.5f))
      s.dirty = true;
  }
  if (moving != s.viewport.interaction_active)
    s.dirty = true;
  s.viewport.interaction_active = moving;
  if (s.dirty)
    DrawImageViewer();
}
