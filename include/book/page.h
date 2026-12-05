/*
 Copyright (C) 2007-2009 Ray Haleblian
 
 This program is free software; you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation; either version 2 of the License, or
 (at your option) any later version.
 
 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 GNU General Public License for more details.
 
 You should have received a copy of the GNU General Public License
 along with this program; if not, write to the Free Software
 Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 
 To contact the copyright holder: rayh23@sourceforge.net
 */

/*
  3DS port modifications by Rigle (summary):
  - Preserved dslibris Page model for flowed text storage.
  - Integrated with 3DS renderer constraints (screen sizing and clipping).
*/
/*!
A Page stores the flowed output from the XML parse and is equipped
to render a full left and right screen of text.

A Book contains a vector of Pages.
*/
#pragma once

#include <3ds.h>
#include "book/page_buffer_utils.h"
#include "book/page_search_data.h"
#include "reader/inline_link_utils.h"
#include "ui/text.h"
#include <cstddef>
#include <vector>

class Book;

class Page {
 public:
	enum SelectableKind { TEXT_LINK, IMAGE };
	struct SelectableRenderEntry {
		SelectableKind kind;
		u16 image_id;
		u32 token_offset;
		u16 href_id;
		u8 screen_index;
		inline_link_utils::LinkRect bounds;
	};

 private:
	struct DrawState;
	class Book *book;
	std::vector<u32> storage;
	page_search::Events search_events_;
	std::vector<SelectableRenderEntry> rendered_selectables_;
	mutable int cached_inline_link_count_;
	void DrawNumber(Text *ts, u16 *number_screen, int position);
	void SyncBufferAlias();
	void InvalidateLinkCountCache();

 public:
	//! Pre-decoded Unicode codepoints, allocated per-page at parse time.
	u32 *buf;
	//! Length of buf.
	int length;
	//! Allocated capacity of buf.
	int capacity;
	//! In a book-long char buffer, where would i begin?
	int start;
	//! Ditto, for end char. 
	int end;
	Page(Book *b);
	Page(Book *b, Text *t);
	~Page();
	u32* GetBuffer() { return buf; }
	int  GetLength() { return length; }
	//! Copy src to buf for len codepoints.
	void SetBuffer(const u32 *src, int len); 
	void AdoptBuffer(page_buffer_utils::OwnedPageBuffer *owned);
	void FreeBuffer();
	const page_search::Events &GetSearchEvents() const { return search_events_; }
	void SetSearchEvents(const page_search::Events &events) { search_events_ = events; }
	const std::vector<SelectableRenderEntry> &GetRenderedSelectables() const {
		return rendered_selectables_;
	}
	size_t GetSelectableCount() const;
	//	void Draw();
	struct Highlight { uint32_t begin, end; };
	//! `position_override` >= 0 draws as if the book were on that page (page
	//! number and bookmark mark); used by the idle pre-render only.
	void Draw(Text *ts, const Highlight *highlight = NULL,
	          int position_override = -1);

	//! Resumable glyph-only walk of the draw token stream (idle prewarm).
	struct GlyphWarmCursor {
		int i = 0;
		bool started = false;
		bool bold = false, italic = false, mono = false;
		bool superscript = false, subscript = false;
		u8 pixel_size = 0;
		u8 script_saved_pixel_size = 0;
		unsigned new_glyphs = 0;  //!< cache misses inserted so far
		unsigned glyph_calls = 0; //!< glyph lookups (hits + misses)
	};
	enum GlyphWarmStatus { WARM_MORE, WARM_DONE, WARM_ABORTED };
	//! Fetches (and so caches) the glyphs Draw() would request, through the
	//! same face/size resolution and GetGlyph path, without drawing. Stops at
	//! `deadline_ms` (osGetTime) or once `max_new_glyphs` misses were inserted.
	GlyphWarmStatus WarmGlyphs(Text *ts, GlyphWarmCursor *cur,
	                           u64 deadline_ms, unsigned max_new_glyphs);
};
