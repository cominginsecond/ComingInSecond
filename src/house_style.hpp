#pragma once
// Coming in Second house style, shared by every module in the plugin: colours, fonts,
// labels, lights, knobs and screws. Include this from each module's .cpp file.
#include "plugin.hpp"
#include <cmath>
#include <cstdlib>


// Colours.
//
// "Seafoam": a dark teal panel with a coloured block behind each group of controls. The blocks are in
// the panel SVGs. Roughly:
//   seafoam #8dbcae  timing and pitch, and the title strip
//   butter  #dcc684  level and range
//   coral   #d98a72  recording, or what the module is about
//   cream   #ece3cc  outputs
//   bare panel       inputs
static const NVGcolor COLOR_PANEL = nvgRGB(0x20, 0x3a, 0x3e);     // the panel itself, dark teal
static const NVGcolor COLOR_CORAL = nvgRGB(0xd9, 0x8a, 0x72);     // the coral blocks
static const NVGcolor COLOR_INK = nvgRGB(0x14, 0x20, 0x1f);       // labels and drawings on the blocks
static const NVGcolor COLOR_CREAM = nvgRGB(0xec, 0xe3, 0xcc);     // labels on the bare panel, lit buttons
static const NVGcolor COLOR_LED = nvgRGB(0x3f, 0xe0, 0xbf);       // LEDs. On a block, draw a dark socket behind them in the SVG
static const NVGcolor COLOR_LIT = nvgRGB(0x74, 0xc9, 0xb3);       // lit keys
static const NVGcolor COLOR_LIT_DARK = nvgRGB(0x1c, 0x7a, 0x68);  // lit controls on dark parts

// Text sizes (px).
static constexpr float TITLE_SIZE = 15.f;
static constexpr float LABEL_SIZE = 10.f;


/** Mint LED. */
template <typename TBase = GrayModuleLightWidget>
struct TSeafoamLight : TBase {
	TSeafoamLight() {
		this->addBaseColor(COLOR_LED);
	}
};
using SeafoamLight = TSeafoamLight<>;


/** Franklin Gothic Medium ships with Windows. Fall back to Rack's own font if it can't be loaded
(macOS, Linux, MetaModule). */
static inline std::shared_ptr<window::Font> loadPanelFont() {
	std::shared_ptr<window::Font> font;
#if defined ARCH_WIN && !defined METAMODULE
	const char* windir = std::getenv("WINDIR");
	std::string fontsDir = std::string(windir ? windir : "C:/Windows") + "/Fonts/framd.ttf";
	font = APP->window->loadFont(fontsDir);
#endif
	if (!font)
		font = APP->window->loadFont(asset::system("res/fonts/DejaVuSans.ttf"));
	return font;
}


/** Static panel art drawn in code: labels and icons that never change. VCV Rack draws them as
widgets. On the MetaModule they are baked into the faceplate PNGs instead (see
metamodule/bake-panels.sh), because the MetaModule turns every widget that draws into a
"display" and lists it in the module's element list. Add these with addPanelArt(). */
struct PanelArt : TransparentWidget {};


/** Adds static panel art to the module widget in VCV Rack. On the MetaModule the art is already
in the faceplate PNG, so it is discarded. */
static inline void addPanelArt(ModuleWidget* w, PanelArt* art) {
#ifdef METAMODULE
	delete art;
#else
	w->addChild(art);
#endif
}


#ifndef METAMODULE
/** Whether the panel art behind a point (in px) is light: the topmost filled shape there, going by the
shapes' bounding boxes. The panel SVGs hold only a few rectangles, so that is close enough. */
static inline bool isPanelLightAt(ModuleWidget* w, Vec pos) {
	app::SvgPanel* panel = w ? dynamic_cast<app::SvgPanel*>(w->getPanel()) : NULL;
	if (!panel || !panel->svg || !panel->svg->handle)
		return false;
	bool light = false;
	for (NSVGshape* s = panel->svg->handle->shapes; s; s = s->next) {
		if (s->fill.type != NSVG_PAINT_COLOR || pos.x < s->bounds[0] || pos.y < s->bounds[1]
			|| pos.x > s->bounds[2] || pos.y > s->bounds[3])
			continue;
		unsigned int c = s->fill.color;
		light = (c & 0xff) + (c >> 8 & 0xff) + (c >> 16 & 0xff) > 3 * 0x80;
	}
	return light;
}
#endif


/** A text label drawn in code, since panel SVG <text> is not rendered by Rack. Positioned by
its centre, in mm. degrees turns it clockwise about its centre: -90 runs it up the panel, reading
from bottom to top. It is dark on the coloured blocks and cream on the bare panel. */
struct PanelLabel : PanelArt {
	std::string text;
	float fontSize;
	float degrees;

	PanelLabel(Vec centerMm, std::string text, float fontSize, float degrees = 0.f) {
		this->text = text;
		this->fontSize = fontSize;
		this->degrees = degrees;
		box.size = mm2px(degrees == 0.f ? Vec(20.f, 6.f) : Vec(6.f, 45.f));
		box.pos = mm2px(centerMm).minus(box.size.div(2));
	}

	void draw(const DrawArgs& args) override {
		std::shared_ptr<window::Font> font = loadPanelFont();
		if (!font || font->handle < 0)
			return;
		nvgFontFaceId(args.vg, font->handle);
		nvgFontSize(args.vg, fontSize);
#ifndef METAMODULE
		bool onBlock = isPanelLightAt(getAncestorOfType<ModuleWidget>(), box.getCenter());
#else
		bool onBlock = false;
#endif
		nvgFillColor(args.vg, onBlock ? COLOR_INK : COLOR_CREAM);
		nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		nvgSave(args.vg);
		nvgTranslate(args.vg, box.size.x / 2, box.size.y / 2);
		nvgRotate(args.vg, nvgDegToRad(degrees));
		nvgText(args.vg, 0, 0, text.c_str(), NULL);
		nvgRestore(args.vg);
	}
};


#ifdef METAMODULE
/** Plain black knobs for the MetaModule, drawn to stay clear on its small screen. The SDK maps res/knobs/NAME.svg to metamodule/assets/knobs/NAME.png. */
struct DarkKnob : app::SvgKnob {
	DarkKnob() {
		minAngle = -0.83f * M_PI;
		maxAngle = 0.83f * M_PI;
	}
};
struct SmallDarkKnob : DarkKnob {
	SmallDarkKnob() {
		setSvg(Svg::load(asset::plugin(pluginInstance, "res/knobs/dark-knob.svg")));
	}
};
struct MediumDarkKnob : DarkKnob {
	MediumDarkKnob() {
		setSvg(Svg::load(asset::plugin(pluginInstance, "res/knobs/dark-knob-medium.svg")));
	}
};
/** Small knob (9 mm on MetaModule): our own on MetaModule, the stock small black knob in VCV Rack. */
using SmallKnob = SmallDarkKnob;
/** Medium knob (10 mm on MetaModule): our own on MetaModule, the stock black knob in VCV Rack. */
using MediumKnob = MediumDarkKnob;
#else
/** Small knob: our own on MetaModule, the stock small black knob in VCV Rack. */
using SmallKnob = RoundSmallBlackKnob;
/** Medium knob: our own on MetaModule, the stock black knob in VCV Rack. */
using MediumKnob = RoundBlackKnob;
#endif


#ifndef METAMODULE
/** Small knob that clicks from one stop to the next. detent gives the stop nearest to a value. The
stops don't have to be evenly spaced, unlike Rack's own snapping. */
struct DetentKnob : SmallKnob {
	std::function<float(float)> detent;
	/** Where the knob would be without the stops, so that small moves add up. */
	float free = 0.f;
	/** The stop it was left at. If it isn't there any more, something else has moved it. */
	float shown = NAN;
	/** Says when the knob has nothing to do. Then it is faint, and can't be turned. */
	std::function<bool()> idle;
	bool turning = false;

	bool isIdle() {
		return module && idle && idle();
	}
	void draw(const DrawArgs& args) override {
		nvgSave(args.vg);
		if (isIdle())
			nvgGlobalAlpha(args.vg, 0.25f);
		SmallKnob::draw(args);
		nvgRestore(args.vg);
	}
	void onButton(const ButtonEvent& e) override {
		// Taken anyway, or a drag would move the module.
		if (isIdle())
			e.consume(this);
		else
			SmallKnob::onButton(e);
	}
	void onDoubleClick(const DoubleClickEvent& e) override {
		if (!isIdle())
			SmallKnob::onDoubleClick(e);
	}
	void onDragEnd(const DragEndEvent& e) override {
		if (turning)
			SmallKnob::onDragEnd(e);
		turning = false;
	}

	void turn(std::function<void()> move) {
		engine::ParamQuantity* pq = getParamQuantity();
		if (!pq || !detent) {
			move();
			return;
		}
		float before = pq->getValue();
		if (before != shown)
			free = before;
		pq->setValue(free);
		float start = pq->getValue();
		move();
		float after = pq->getValue();
		if (after == start) {
			pq->setValue(before);
			return;
		}
		free = after;
		pq->setValue(detent(free));
		shown = pq->getValue();
	}
	void onDragStart(const DragStartEvent& e) override {
		shown = NAN;
		turning = !isIdle();
		if (turning)
			SmallKnob::onDragStart(e);
	}
	void onDragMove(const DragMoveEvent& e) override {
		if (turning && !isIdle())
			turn([&]() { SmallKnob::onDragMove(e); });
	}
	void onHoverScroll(const HoverScrollEvent& e) override {
		if (!isIdle())
			turn([&]() { SmallKnob::onHoverScroll(e); });
	}
	void onLeave(const LeaveEvent& e) override {
		shown = NAN;
		SmallKnob::onLeave(e);
	}
};
#endif


/** Vertical fader with a lit handle. Rack's stock track is a black slot that is hard to see on the
MetaModule, so this uses res/sliders/fader-track.svg (gray slot, light outline, tick marks).
Create it with createLightParamCentered, passing a light for the handle's brightness. On
MetaModule the track maps to metamodule/assets/sliders/fader-track.png. */
struct LitFader : VCVLightSlider<SeafoamLight> {
	LitFader() {
		setBackgroundSvg(Svg::load(asset::plugin(pluginInstance, "res/sliders/fader-track.svg")));
	}
};


/** Adds the four black corner screws. */
#ifndef METAMODULE
/** For making the MetaModule faceplates only. When the COMINGINSECOND_BAKE_PANELS environment
variable is set, each module widget keeps just its panel and PanelArt, so Rack's screenshot
mode renders the faceplate with its labels and icons. Call at the end of the widget's
constructor. */
static inline void stripForPanelBaking(ModuleWidget* w) {
	if (!std::getenv("COMINGINSECOND_BAKE_PANELS"))
		return;
	std::vector<Widget*> remove;
	for (Widget* child : w->children) {
		if (child != w->getPanel() && !dynamic_cast<PanelArt*>(child))
			remove.push_back(child);
	}
	for (Widget* child : remove) {
		w->removeChild(child);
		delete child;
	}
}
#endif


static inline void addScrews(ModuleWidget* w) {
	w->addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, 0)));
	w->addChild(createWidget<ScrewBlack>(Vec(w->box.size.x - 2 * RACK_GRID_WIDTH, 0)));
	w->addChild(createWidget<ScrewBlack>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
	w->addChild(createWidget<ScrewBlack>(Vec(w->box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
}
