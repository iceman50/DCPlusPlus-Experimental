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

#ifndef DWT_APPEARANCE_H
#define DWT_APPEARANCE_H

#include "WindowsHeaders.h"
#include "forward.h"

#include <functional>
#include <list>
#include <vector>

namespace dwt {

class Widget;

/** \ingroup Appearance
 * Determines how a widget participates in application appearance changes.
 */
enum class AppearancePolicy {
	/** Use the policy inherited from the application and the widget type. */
	Inherit,
	/** Paint framework-owned chrome while preserving application content colors. */
	FrameworkChrome,
	/** Preserve colors and formatting explicitly supplied by the application. */
	ApplicationContent,
	/** Leave the widget entirely under operating-system control. */
	Native
};

/** \ingroup Appearance
 * Application-wide visual appearance service.
 *
 * DWT uses native controls for behavior, input, metrics and accessibility. With
 * manual rendering it paints their visual chrome with this palette so the same
 * implementation works on Windows 7 and later. High contrast always overrides
 * the configured mode and palette.
 */
class Appearance {
public:
	enum class Mode {
		System,
		Light,
		Dark
	};

	/** Select palette painting independently of the light/dark preference. */
	enum class Rendering {
		/** Existing behavior: manual when dark, native otherwise. */
		Automatic,
		/** Paint with the supplied palette in both light and dark modes. */
		CustomPalette,
		/** When dark, let Windows draw dark what it can (Windows 10 1903 and later): the caption,
		 * menus, scroll bars and the controls that have a dark visual style. DWT paints the rest
		 * in Windows' dark colors (nativeDarkPalette), not the supplied palette, which is kept
		 * for when the mode is light. Elsewhere, and when light, the same as Automatic. */
		NativeDark
	};

	/** Semantic colors used by framework renderers. */
	struct Palette {
		COLORREF background;
		COLORREF surface;
		COLORREF text;
		COLORREF disabledText;
		COLORREF border;
		COLORREF accent;
		COLORREF highlightText;
	};

	typedef std::function<void ()> Callback;
	typedef std::list<Callback> CallbackList;
	typedef CallbackList::iterator CallbackIter;

	Appearance();
	~Appearance();

	Appearance(const Appearance&) = delete;
	Appearance& operator=(const Appearance&) = delete;

	/** Return the neutral dark palette supplied by DWT. */
	static Palette defaultPalette();
	/** Windows' own dark colors, used for what DWT paints in native dark mode. */
	static Palette nativeDarkPalette();
	/** Whether Windows can draw dark itself (Rendering::NativeDark): Windows 10 1903 or later. */
	static bool supportsNativeDark();

	/**
	 * Set the requested mode and manual palette, then refresh every DWT widget.
	 * Uses Rendering::Automatic, including after an explicit custom configuration.
	 * Call this on the application's GUI thread.
	 */
	void configure(Mode mode, const Palette& palette);

	/**
	 * Explicitly select rendering while retaining Mode as the light/dark preference.
	 * CustomPalette uses the existing manual renderers, including custom frames
	 * and native-dialog adaptation. High contrast always restores native rendering.
	 * Call this on the application's GUI thread.
	 */
	void configure(Mode mode, const Palette& palette, Rendering rendering);

	Mode getMode() const { return mode; }
	Rendering getRendering() const { return rendering; }
	/** Default typography for controls, menus and application-drawn captions. */
	void setFont(const FontPtr& font, unsigned sourceDpi);
	const FontPtr& getFont() const { return font; }
	FontPtr getFontForDpi(unsigned dpi) const;
	/** Application preference, independent of imported palettes. Updates open dialogs. */
	void setDialogBorders(bool enabled);
	bool getDialogBorders() const { return dialogBorders; }
	bool isDark() const { return dark; }
	bool isSystemDark() const { return systemDark; }
	bool isHighContrast() const { return highContrast; }
	bool isManual() const { return !highContrast && (dark || rendering == Rendering::CustomPalette); }
	/** Whether a dark palette is in use (isManual() with a dark background). Windows is then asked
	 * to draw what it draws for the application, such as its menus and file dialogs, dark too. */
	bool isDarkPalette() const;
	/** Windows draws dark what it can (see Rendering::NativeDark); DWT paints the rest, so
	 * isManual() is true as well. */
	bool isNativeDark() const { return nativeDark; }
	unsigned getGeneration() const { return generation; }
	bool isUpdating() const { return updateDepth != 0; }

	/** Defer explicit synchronous repaints until all theme colors and fonts agree.
	 * Nested scopes share a single final repaint of the application windows. */
	class UpdateScope {
	public:
		explicit UpdateScope(Appearance& owner) : owner(owner) { ++owner.updateDepth; }
		~UpdateScope();
		UpdateScope(const UpdateScope&) = delete;
		UpdateScope& operator=(const UpdateScope&) = delete;
	private:
		Appearance& owner;
	};

	const Palette& getPalette() const { return active; }
	/** The palette last passed to configure(), which getPalette() differs from in high
	 * contrast and native dark mode. */
	const Palette& getConfiguredPalette() const { return configured; }
	/** Colors for application-drawn surfaces, including native light and high contrast. */
	Palette getDrawPalette() const;
	COLORREF getContentBackground() const;
	COLORREF getContentText() const;
	const BrushPtr& getBackgroundBrush() const { return backgroundBrush; }
	const BrushPtr& getSurfaceBrush() const { return surfaceBrush; }

	/** Refresh system preference and high-contrast state. */
	bool refreshSystemState();

	/** Return true for messages which may change colors or contrast policy. */
	bool isColorSchemeMessage(const MSG& msg) const;

	/** Reapply the current appearance to all completely constructed widgets. */
	void applyAll();

	/** Share the scrollbar renderer with native dialog controls. The caller keeps
	 * this appearance alive and clears decorations before destroying the host. */
	void refreshScrollbars(HWND host);
	static void clearScrollbars(HWND host);

	/** Observe appearance changes. The iterator remains valid until removed. */
	CallbackIter onChanged(const Callback& callback);
	void removeChanged(const CallbackIter& callback);

	/** Blend overlay into base; weight is the overlay contribution in 0..255. */
	static COLORREF blend(COLORREF base, COLORREF overlay, BYTE weight);

private:
	friend class Widget;

	void addWidget(Widget* widget);
	void removeWidget(Widget* widget);
	void apply(Widget* widget);
	/** `handled`: a callback of the widget has handled the message already. */
	bool handleMessage(Widget* widget, const MSG& msg, LRESULT& retVal, bool handled);
	/** Paint a child control's sunken client edge (WS_EX_CLIENTEDGE) in the palette's colors, over
	 * the one Windows draws in its system colors, light on any background. */
	void paintClientEdge(Widget* widget);
	void updateActivePalette();
	void changed();
	void finishUpdate();
	void scheduleSystemRefresh(bool forceApply);
	/** Give a widget's window the dark visual style of its class in native dark mode, or take
	 * it away again; decides whether DWT still paints the widget (Widget::nativeTheme). */
	void applyNativeTheme(Widget* widget);

	static Palette sanitize(Palette palette);
	static bool queryHighContrast();
	static bool querySystemDarkPreference();

	Mode mode;
	Rendering rendering;
	Palette configured;
	Palette active;
	bool highContrast;
	bool systemDark;
	bool dark;
	bool nativeDark = false;
	bool applying;
	bool systemRefreshPending;
	bool systemRefreshRequiresApply;
	unsigned generation;
	unsigned updateDepth = 0;
	bool dialogBorders = true;
	std::vector<Widget*> widgets;
	CallbackList callbacks;
	BrushPtr backgroundBrush;
	BrushPtr surfaceBrush;
	FontPtr font;
	unsigned fontDpi = 96;
};

}

#endif
