/*
  DC++ Widget Toolkit

  Copyright (c) 2026 iceman50

  All rights reserved.

  Redistribution and use in source and binary forms, with or without modification,
  are permitted provided that the following conditions are met:

      * Redistributions of source code must retain the above copyright notice,
        this list of conditions and the following disclaimer.
      * Redistributions in binary form must reproduce the above copyright notice,
        this list of conditions and the following disclaimer in the documentation
        and/or other materials provided with the distribution.
      * Neither the name of the DWT nor the names of its contributors
        may be used to endorse or promote products derived from this software
        without specific prior written permission.

  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
  ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
  WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
  IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT,
  INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
  (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
  LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
  ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
  OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
  OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

#ifndef DWT_WIDGETS_APPEARANCEDRAW_H
#define DWT_WIDGETS_APPEARANCEDRAW_H

#include <dwt/Appearance.h>
#include <dwt/CanvasClasses.h>

namespace dwt {

class Button;
class ComboBox;
class GroupBox;
class Header;
class Control;
class StatusBar;
class ToolBar;

/** Private renderers for native controls whose visual styles cannot consume a
 * caller-supplied dark palette. Input, metrics and accessibility remain owned by
 * the underlying Windows control; these functions replace painting only. */
namespace appearance_detail {

/** Use the same Windows glyph as native table checkboxes, retaining custom backgrounds. */
bool drawThemedCheckBox(Canvas& canvas, const Rectangle& bounds, UINT checkState,
	bool disabled, bool pressed, bool hot);

/** Smooth palette-colored radio glyph, shared by toolkit and native dialogs. */
void drawRadioGlyph(Canvas& canvas, const Rectangle& bounds, COLORREF background,
	COLORREF fill, COLORREF border, bool checked);

LRESULT drawButton(Button& button, NMCUSTOMDRAW& data, const Appearance::Palette& palette);

/** Where drawButton puts the image and the caption of a push button within bounds (the image
 * rectangle is empty when the button has none). The caption gets the room it needs whenever the
 * button has it, at the expense of the spacing around it. */
struct ButtonLayout {
	Rectangle image;
	Rectangle text;
};
ButtonLayout layoutButtonContent(Button& button, const Rectangle& bounds);
/** The width drawButton needs to show a push button's image and its whole caption with normal
 * spacing; 0 for buttons it doesn't lay out this way (check boxes, radio buttons, command links,
 * multiline captions and image lists not aligned left). */
long buttonContentWidth(Button& button);
LRESULT drawHeader(Header& header, NMCUSTOMDRAW& data, const Appearance::Palette& palette);
LRESULT drawToolBar(ToolBar& toolbar, NMTBCUSTOMDRAW& data, const Appearance::Palette& palette);

void drawGroupBox(GroupBox& group, Canvas& canvas, const Appearance::Palette& palette);
void drawComboBox(ComboBox& combo, Canvas& canvas, const Appearance::Palette& palette);
void drawSpinner(Control& owner, HWND spinner, Canvas& canvas, const Appearance::Palette& palette);
void drawStatusBar(StatusBar& status, Canvas& canvas, const Appearance::Palette& palette);

bool canDrawComboBox(const ComboBox& combo);
bool canDrawStatusBar(const StatusBar& status);

}

}

#endif
