// The panel and drawing screen for Longhand.cpp, which includes this after its module.


/** Undo for one mouse stroke, or for clearing a lane. */
struct DrawStrokeAction : history::ModuleAction {
	int lane;
	int first;
	std::vector<float> before, after;
	/** How much of a lane with SYNC off is used. */
	double contentBefore = 0.0, contentAfter = 0.0;

	DrawStrokeAction() {
		name = "draw LFO";
	}
	void apply(const std::vector<float>& points, double content) {
		Longhand* module = dynamic_cast<Longhand*>(APP->engine->getModule(moduleId));
		if (!module)
			return;
		std::copy(points.begin(), points.end(), module->lanes[lane].points.begin() + first);
		module->lanes[lane].content = content;
		module->lanes[lane].remeasure();
	}
	void undo() override {
		apply(before, contentBefore);
	}
	void redo() override {
		apply(after, contentAfter);
	}
};


/** Puts a lane back to a flat line at 0 V. Ctrl+Z brings the drawing back. */
static void clearLane(Longhand* module, int i) {
	Longhand::Lane& lane = module->lanes[i];
	DrawStrokeAction* h = new DrawStrokeAction;
	h->name = "clear LFO lane";
	h->moduleId = module->id;
	h->lane = i;
	h->first = 0;
	h->before = lane.points;
	h->contentBefore = lane.content;
	lane.clear();
	h->after = lane.points;
	APP->history->push(h);
}


/** Undo for a knob recording, or for switching SYNC, which changes the drawing too. It joins the history when the recording starts, so undoing it midway
calls the recording off. What was recorded is kept at that point, for redo. */
struct RecordAction : history::ModuleAction {
	Longhand::Take before, after;

	RecordAction() {
		name = "record LFO";
	}
	void undo() override {
		Longhand* module = dynamic_cast<Longhand*>(APP->engine->getModule(moduleId));
		if (!module)
			return;
		module->saveTake(before.lane, after);
		module->restoreTake(before);
	}
	void redo() override {
		Longhand* module = dynamic_cast<Longhand*>(APP->engine->getModule(moduleId));
		if (module)
			module->restoreTake(after);
	}
};

/** Adds a recording that has just started to the undo history. */
static void pushRecording(Longhand* module) {
	if (!module || !module->takeStarted)
		return;
	RecordAction* h = new RecordAction;
	h->moduleId = module->id;
	h->before = module->beforeTake;
	if (module->takeIsSync)
		h->name = "switch LFO sync";
	module->takeStarted = false;
	APP->history->push(h);
}


/** Undo for a standard shape, which also changes the lane's length and speed. */
struct StandardShapeAction : history::ModuleAction {
	Longhand::Take before, after;
	float speedBefore, speedAfter;

	void apply(const Longhand::Take& take, float speed) {
		Longhand* module = dynamic_cast<Longhand*>(APP->engine->getModule(moduleId));
		if (!module)
			return;
		module->restoreTake(take);
		module->params[Longhand::SPEED_PARAM + take.lane].setValue(speed);
	}
	void undo() override {
		apply(before, speedBefore);
	}
	void redo() override {
		apply(after, speedAfter);
	}
};

static void pickStandardShape(Longhand* module, int i, int shape, double cycleBeats) {
	engine::Param& speed = module->params[Longhand::SPEED_PARAM + i];
	StandardShapeAction* h = new StandardShapeAction;
	h->name = "standard LFO shape";
	h->moduleId = module->id;
	module->saveTake(i, h->before);
	h->speedBefore = speed.getValue();
	module->drawStandardShape(i, shape, cycleBeats);
	module->saveTake(i, h->after);
	h->speedAfter = speed.getValue();
	APP->history->push(h);
}

static void appendStandardShapes(Menu* menu, Longhand* module, int i) {
	static const std::vector<std::string> shapes = {"Sine", "Triangle", "Square", "Up ramp", "Down ramp"};
	static const std::vector<std::pair<std::string, double>> timings = {
		{"1/16 note", 0.25}, {"1/8 note", 0.5}, {"1/4 note", 1}, {"1/2 note", 2}, {"Whole note", 4},
		{"2 measures", 8}, {"4 measures", 16}, {"8 measures", 32}, {"16 measures", 64},
	};
	const auto& cycles = module->lanes[i].sync ? timings : FREE_CYCLES;
	for (int shape = 0; shape < (int) shapes.size(); shape++) {
		menu->addChild(createSubmenuItem(shapes[shape], "", [=, &cycles](Menu* menu) {
			for (const auto& timing : cycles) {
				double beats = timing.second;
				menu->addChild(createMenuItem(timing.first, "", [=]() {
					// A recording may have started while the menu was open.
					if (module->recState != Longhand::REC_ON || module->recLane != i)
						pickStandardShape(module, i, shape, beats);
				}));
			}
		}));
	}
}


/** Undo for adding, moving or removing a trigger input. */
struct TriggersAction : history::ModuleAction {
	Longhand::Triggers before, after;

	void apply(const Longhand::Triggers& triggers) {
		Longhand* module = dynamic_cast<Longhand*>(APP->engine->getModule(moduleId));
		if (module)
			module->triggers = triggers;
	}
	void undo() override {
		apply(before);
	}
	void redo() override {
		apply(after);
	}
};

static TriggersAction* triggersAction(Longhand* module, std::string name, const Longhand::Triggers& before) {
	TriggersAction* h = new TriggersAction;
	h->name = name;
	h->moduleId = module->id;
	h->before = before;
	h->after = module->triggers;
	return h;
}

/** Removes trigger inputs, unplugging their cables, as one undoable step. */
static void removeTriggers(Longhand* module, const std::vector<int>& numbers, std::string name) {
	if (numbers.empty())
		return;
	history::ComplexAction* all = new history::ComplexAction;
	all->name = name;
	ModuleWidget* mw = APP->scene ? APP->scene->rack->getModule(module->id) : NULL;
	Longhand::Triggers before = module->triggers;
	for (int n : numbers) {
		PortWidget* port = mw ? mw->getInput(Longhand::TRIGGER_INPUT + n) : NULL;
		if (port) {
			for (CableWidget* cable : APP->scene->rack->getCompleteCablesOnPort(port)) {
				history::CableRemove* h = new history::CableRemove;
				h->setCable(cable);
				all->push(h);
				APP->scene->rack->removeCable(cable);
				delete cable;
			}
		}
		module->triggers[n].active = false;
	}
	all->push(triggersAction(module, name, before));
	APP->history->push(all);
}

static void removeTrigger(Longhand* module, int n) {
	removeTriggers(module, {n}, "remove trigger input");
}

/** The trigger inputs of one lane, or of every lane if it is -1. */
static std::vector<int> triggersOn(Longhand* module, int lane) {
	std::vector<int> numbers;
	for (int n = 0; n < MAX_TRIGGERS; n++)
		if (module->triggers[n].active && (lane < 0 || module->triggers[n].lane == lane))
			numbers.push_back(n);
	return numbers;
}

static void appendMarkerSnap(Menu* menu, Longhand* module, bool disabled = false) {
	menu->addChild(createIndexSubmenuItem("Snap markers and triggers to", SNAP_NAMES,
		[=]() { return snapIndex(module->markerSnap); },
		[=](size_t k) { module->markerSnap = SNAPS[k]; }, disabled));
}

/** Removes the trigger inputs and markers of one lane, or of every lane if it is -1. */
static void clearTriggers(Longhand* module, int lane) {
	removeTriggers(module, triggersOn(module, lane), lane < 0 ? "clear all triggers" : string::f("clear lane %d triggers", lane + 1));
}


/** One marker of a trigger input. */
struct Marker {
	int trigger;
	int index;
	Marker(int trigger = -1, int index = 0) : trigger(trigger), index(index) {}
	bool found() const {
		return trigger >= 0;
	}
};

static void removeMarker(Longhand* module, Marker m) {
	Longhand::Triggers before = module->triggers;
	module->removeMarker(m.trigger, m.index);
	APP->history->push(triggersAction(module, "remove marker", before));
}

static void appendMarkerMenu(Menu* menu, Longhand* module, Marker m) {
	const Longhand::Trigger& t = module->triggers[m.trigger];
	std::string letter = Longhand::triggerName(m.trigger);
	menu->addChild(createMenuLabel(string::f("Marker %s%d, lane %d at %s", letter.c_str(), m.index + 1, t.lane + 1,
		module->placeText(t.lane, t.beats[m.index]).c_str())));
	if (t.count > 1)
		menu->addChild(createMenuItem("Remove this marker", "", [=]() { removeMarker(module, m); }));
	menu->addChild(createMenuItem("Remove trigger input " + letter + (t.count > 1 ? " and all its markers" : ""), "",
		[=]() { removeTrigger(module, m.trigger); }));
}


/** The screen: four lanes, or only the selected one, filling it. */
struct DrawScreen : OpaqueWidget {
	static constexpr float WHEEL_ZOOM = 0.0012f;
	/** Zooming in on time stops when this many points fill the screen. */
	static constexpr float MIN_VISIBLE_POINTS = 24.f;
	/** Mouse travel that turns a click into a stroke, in screen pixels. */
	static constexpr float CLICK_SLOP = 3.f;

	Longhand* module;

	// The stroke in progress.
	bool drawing = false;
	bool panning = false;
	bool changed = false;
	bool onClear = false;
	Vec hoverPos = Vec(-1.f, -1.f);
	int strokeLane = 0;
	Vec dragStartMouse, dragStartPos;
	int lastIndex = 0;
	float lastHeight = 0.f;
	int firstChanged = 0, lastChanged = 0;
	std::vector<float> beforeStroke;
	double contentBeforeStroke = 0.0;
	/** The stroke was on a lane with no length, so it did nothing but say so. */
	bool refused = false;
	int hintLane = -1;
	double hintUntil = 0.0;
	float lastZoom = -1.f;

	/** How far each lane is scrolled, 0 to 1. They part ways when their cursors do. The SCROLL knob shows the
	selected lane's, and turning it moves them all. */
	double scrolls[NUM_LANES] = {};
	float lastScroll = -1.f;
	double lastCursor[NUM_LANES] = {-1.0, -1.0, -1.0, -1.0};
	/** A marker is being dragged, so the view has to stay still. */
	bool held = false;

	/** The part of a lane on show, as fractions of its length and height. */
	struct View {
		double start, width;
		float bottom, height;
	};

	bool isExpanded() {
		return module && module->expanded;
	}

	/** Length to show. While open recording makes a lane longer, the screen doubles to fit. */
	double shownBeats(int i) {
		if (!module)
			return 16.0;
		if (!module->recordingOpen(i))
			return module->lengthOf(i);
		double beats = module->recFromZero ? std::max(module->recBase, 8.0) : module->recBase;
		while (beats < module->lanes[i].length)
			beats *= 2.0;
		return std::min(beats, module->maxBeats(i));
	}

	/** The fraction of a lane's length on show for a ZOOM TIME knob position. */
	double widthAt(int i, float zoom) {
		double narrowest = std::min(1.0, MIN_VISIBLE_POINTS / (shownBeats(i) * POINTS_PER_BEAT));
		return std::max(narrowest, std::pow(1024.0, -(double) zoom));
	}

	double scrollOf(int i) {
		float knob = module->params[Longhand::SCROLL_PARAM].getValue();
		return knob == lastScroll ? scrolls[i] : knob;
	}

	/** The ZOOM TIME knob zooms around each lane's cursor, which stays where it is on the screen. The mouse
	wheel zooms around the mouse instead, and sets lastZoom so this leaves it be. After that the view follows
	any cursor that is moving. One that isn't can be scrolled away from. */
	void step() override {
		OpaqueWidget::step();
		if (!module)
			return;
		float zoom = module->params[Longhand::ZOOM_TIME_PARAM].getValue();
		for (int i = 0; i < NUM_LANES; i++) {
			scrolls[i] = scrollOf(i);
			double cursor = module->lanes[i].position / shownBeats(i);
			double width = widthAt(i, zoom);
			if (lastZoom >= 0.f && zoom != lastZoom && width < 1.0) {
				double before = widthAt(i, lastZoom);
				double onScreen = (cursor - scrolls[i] * (1.0 - before)) / before;
				// A cursor that is out of sight is brought to the middle.
				if (onScreen < 0.0 || onScreen > 1.0)
					onScreen = 0.5;
				scrolls[i] = clampBeats((cursor - onScreen * width) / (1.0 - width), 0.0, 1.0);
			}
			bool moving = lastCursor[i] >= 0.0 && cursor != lastCursor[i];
			lastCursor[i] = cursor;
			if (moving && width < 1.0 && !drawing && !held) {
				// Keep it in the middle half, so that there is always something to see ahead of it.
				double start = clampBeats(scrolls[i] * (1.0 - width), cursor - 0.75 * width, cursor - 0.25 * width);
				scrolls[i] = clampBeats(start / (1.0 - width), 0.0, 1.0);
			}
		}
		Param& scroll = module->params[Longhand::SCROLL_PARAM];
		scroll.setValue(scrolls[module->selected]);
		lastScroll = scroll.getValue();
		lastZoom = zoom;
	}

	View viewOf(int i) {
		View v = {0.0, 1.0, 0.f, 1.f};
		if (!module)
			return v;
		v.width = widthAt(i, module->params[Longhand::ZOOM_TIME_PARAM].getValue());
		v.start = scrollOf(i) * (1.0 - v.width);
		v.height = std::pow(32.f, -module->params[Longhand::ZOOM_VOLTS_PARAM].getValue());
		v.bottom = clamp(module->viewCenter - v.height / 2.f, 0.f, 1.f - v.height);
		return v;
	}

	/** The rectangle a lane is drawn in. A little margin keeps lines at the limits visible. */
	Rect laneRect(int i) {
		const float margin = 2.f;
		if (isExpanded())
			return Rect(Vec(0, margin), Vec(box.size.x, box.size.y - 2 * margin));
		float h = box.size.y / NUM_LANES;
		return Rect(Vec(0, i * h + margin), Vec(box.size.x, h - 2 * margin));
	}

	int laneAt(Vec pos) {
		if (isExpanded())
			return module->selected;
		return clamp((int) (pos.y / box.size.y * NUM_LANES), 0, NUM_LANES - 1);
	}

	/** Each lane's CLEAR button, left of the voltage labels. */
	Rect clearRect(int i) {
		return Rect(Vec(box.size.x - 74.f, laneRect(i).pos.y + 1.f), Vec(34.f, 12.f));
	}

	bool isRecording(int i) {
		return module && module->recState == Longhand::REC_ON && module->recLane == i;
	}

	/** Where a trigger's marker is across the screen, or -1 if it is out of view. */
	float markerX(int n, int k = 0) {
		if (!module)
			return -1.f;
		const Longhand::Trigger& t = module->triggers[n];
		if (!t.active || k >= t.count || (isExpanded() && t.lane != module->selected) || t.beats[k] >= shownBeats(t.lane))
			return -1.f;
		View v = viewOf(t.lane);
		double x = (t.beats[k] / shownBeats(t.lane) - v.start) / v.width * box.size.x;
		return x >= 0.0 && x <= box.size.x ? x : -1.f;
	}

	/** The marker nearest to x, if one is within reach. lane limits it to one lane. */
	Marker markerNear(float x, float reach, int lane = -1) {
		Marker best;
		for (int n = 0; n < MAX_TRIGGERS; n++) {
			if (lane >= 0 && module->triggers[n].lane != lane)
				continue;
			for (int k = 0; k < MAX_MARKERS; k++) {
				float mx = markerX(n, k);
				if (mx < 0.f || std::fabs(mx - x) > reach)
					continue;
				reach = std::fabs(mx - x);
				best = Marker(n, k);
			}
		}
		return best;
	}

	/** The place in a lane at x, as finely as the mouse can point. */
	double beatsAt(int i, float x) {
		View v = viewOf(i);
		double length = shownBeats(i);
		return clampBeats((v.start + clamp(x / box.size.x, 0.f, 1.f) * v.width) * length, 0.0, length - 1e-6);
	}

	// ---- Mouse ----------------------------------------------------------------------------------

	int indexAt(int i, Vec pos) {
		View v = viewOf(i);
		double beats = (v.start + clamp(pos.x / box.size.x, 0.f, 1.f) * v.width) * shownBeats(i);
		int count = clamp((int) std::ceil(shownBeats(i) * POINTS_PER_BEAT - 1e-6), 1, MAX_POINTS);
		return clamp((int) std::round(beats * POINTS_PER_BEAT), 0, count - 1);
	}

	float heightAt(int i, Vec pos) {
		View v = viewOf(i);
		Rect r = laneRect(i);
		return clamp(v.bottom + (1.f - (pos.y - r.pos.y) / r.size.y) * v.height, 0.f, 1.f);
	}

	void onButton(const ButtonEvent& e) override {
		if (module && e.button == GLFW_MOUSE_BUTTON_RIGHT && e.action == GLFW_PRESS) {
			Marker m = markerNear(e.pos.x, 3.f, laneAt(e.pos));
			if (m.found()) {
				appendMarkerMenu(createMenu(), module, m);
				e.consume(this);
				return;
			}
		}
		if (!module || e.button != GLFW_MOUSE_BUTTON_LEFT) {
			// Right-click opens the module's menu, as it does on the rest of the panel.
			Widget::onButton(e);
			return;
		}
		if (e.action == GLFW_PRESS) {
			dragStartPos = e.pos;
			int i = laneAt(e.pos);
			onClear = clearRect(i).contains(e.pos);
			if (onClear && !isRecording(i))
				clearLane(module, i);
			panning = !onClear && (e.mods & RACK_MOD_MASK) == GLFW_MOD_SHIFT;
		}
		e.consume(this);
	}

	void onHover(const HoverEvent& e) override {
		hoverPos = e.pos;
		OpaqueWidget::onHover(e);
	}

	void onLeave(const LeaveEvent& e) override {
		hoverPos = Vec(-1.f, -1.f);
	}

	void onDragStart(const DragStartEvent& e) override {
		if (!module || e.button != GLFW_MOUSE_BUTTON_LEFT)
			return;
		dragStartMouse = APP->scene->rack->getMousePos();
		changed = refused = false;
		strokeLane = laneAt(dragStartPos);
		module->selected = strokeLane;
		// The recording owns its lane until it finishes.
		drawing = !panning && !onClear && !isRecording(strokeLane);
		if (drawing) {
			beforeStroke = module->lanes[strokeLane].points;
			contentBeforeStroke = module->lanes[strokeLane].content;
			lastIndex = indexAt(strokeLane, dragStartPos);
			lastHeight = heightAt(strokeLane, dragStartPos);
			firstChanged = lastChanged = lastIndex;
		}
	}

	void onDragMove(const DragMoveEvent& e) override {
		if (!module || e.button != GLFW_MOUSE_BUTTON_LEFT)
			return;
		if (panning) {
			Vec delta = e.mouseDelta.div(getAbsoluteZoom());
			scrollTime(-delta.x / box.size.x);
			module->viewCenter = viewCenterClamped(module->viewCenter + delta.y / laneRect(strokeLane).size.y * viewOf(strokeLane).height);
			return;
		}
		if (!drawing || isRecording(strokeLane))
			return;
		Vec pos = dragStartPos.plus(APP->scene->rack->getMousePos().minus(dragStartMouse));
		int index = indexAt(strokeLane, pos);
		float height = heightAt(strokeLane, pos);
		// A click on its own draws nothing. It moves the lane's cursor instead, in onDragEnd().
		if (!changed && pos.minus(dragStartPos).norm() * getAbsoluteZoom() < CLICK_SLOP)
			return;
		if (module->noLength(strokeLane)) {
			refused = true;
			hintLane = strokeLane;
			hintUntil = system::getTime() + 2.0;
			return;
		}
		changed = true;
		Longhand::Lane& lane = module->lanes[strokeLane];
		if (!lane.sync)
			lane.content = std::max(lane.content, module->lengthOf(strokeLane));
		std::vector<float>& points = lane.points;
		int step = index >= lastIndex ? 1 : -1;
		int distance = std::abs(index - lastIndex);
		for (int k = 0; k <= distance; k++)
			points[lastIndex + k * step] = module->heightToVolts(strokeLane, distance ? crossfade(lastHeight, height, float(k) / distance) : height);
		firstChanged = std::min(firstChanged, index);
		lastChanged = std::max(lastChanged, index);
		lastIndex = index;
		lastHeight = height;
		module->lanes[strokeLane].remeasure();
	}

	void onDragEnd(const DragEndEvent& e) override {
		if (module && drawing && !changed && !refused) {
			module->seekBeats = (double) indexAt(strokeLane, dragStartPos) / POINTS_PER_BEAT;
			module->seekLane = strokeLane;
		}
		if (module && drawing && changed) {
			const std::vector<float>& points = module->lanes[strokeLane].points;
			DrawStrokeAction* h = new DrawStrokeAction;
			h->moduleId = module->id;
			h->lane = strokeLane;
			h->first = firstChanged;
			h->before.assign(beforeStroke.begin() + firstChanged, beforeStroke.begin() + lastChanged + 1);
			h->after.assign(points.begin() + firstChanged, points.begin() + lastChanged + 1);
			h->contentBefore = contentBeforeStroke;
			h->contentAfter = module->lanes[strokeLane].content;
			APP->history->push(h);
		}
		drawing = panning = changed = refused = onClear = false;
	}

	float viewCenterClamped(float center) {
		float h = viewOf(module->selected).height / 2.f;
		return clamp(center, h, 1.f - h);
	}

	/** Moves the view by a fraction of the screen's width. */
	void scrollTime(double screens) {
		View v = viewOf(module->selected);
		if (v.width >= 1.0)
			return;
		double start = clampBeats(v.start + screens * v.width, 0.0, 1.0 - v.width);
		module->params[Longhand::SCROLL_PARAM].setValue(start / (1.0 - v.width));
	}

	void onHoverScroll(const HoverScrollEvent& e) override {
		if (!module)
			return;
		int mods = APP->window->getMods() & RACK_MOD_MASK;
		int i = laneAt(e.pos);
		float wheel = e.scrollDelta.y;
		if (mods == GLFW_MOD_SHIFT) {
			// Some systems turn Shift+wheel into sideways scrolling.
			scrollTime(-(wheel != 0.f ? wheel : e.scrollDelta.x) / 500.0);
		}
		else if (mods == GLFW_MOD_ALT) {
			float under = heightAt(i, e.pos);
			float fraction = (under - viewOf(i).bottom) / viewOf(i).height;
			Param& zoom = module->params[Longhand::ZOOM_VOLTS_PARAM];
			zoom.setValue(clamp(zoom.getValue() + wheel * WHEEL_ZOOM, 0.f, 1.f));
			// Keep the voltage under the mouse where it is.
			module->viewCenter = viewCenterClamped(under + (0.5f - fraction) * viewOf(i).height);
		}
		else if (mods == 0) {
			double fraction = clamp(e.pos.x / box.size.x, 0.f, 1.f);
			View v = viewOf(i);
			double under = v.start + fraction * v.width;
			Param& zoom = module->params[Longhand::ZOOM_TIME_PARAM];
			zoom.setValue(clamp(zoom.getValue() + wheel * WHEEL_ZOOM, 0.f, 1.f));
			lastZoom = zoom.getValue();
			double width = viewOf(i).width;
			if (width < 1.0)
				module->params[Longhand::SCROLL_PARAM].setValue(clampBeats((under - fraction * width) / (1.0 - width), 0.0, 1.0));
		}
		else {
			return;
		}
		e.consume(this);
	}

	// ---- Drawing --------------------------------------------------------------------------------

	static void line(NVGcontext* vg, float x1, float y1, float x2, float y2, NVGcolor color, float width) {
		nvgBeginPath(vg);
		nvgMoveTo(vg, x1, y1);
		nvgLineTo(vg, x2, y2);
		nvgStrokeColor(vg, color);
		nvgStrokeWidth(vg, width);
		nvgStroke(vg);
	}

	static void text(NVGcontext* vg, float x, float y, std::string s, float size, NVGcolor color, int align) {
		std::shared_ptr<window::Font> font = loadPanelFont();
		if (!font || font->handle < 0)
			return;
		nvgFontFaceId(vg, font->handle);
		nvgFontSize(vg, size);
		nvgFillColor(vg, color);
		nvgTextAlign(vg, align);
		nvgText(vg, x, y, s.c_str(), NULL);
	}

	static float yOf(float height, const View& v, const Rect& r) {
		return r.pos.y + r.size.y * (1.f - (height - v.bottom) / v.height);
	}

	void drawGrid(NVGcontext* vg, int i) {
		View v = viewOf(i);
		Rect r = laneRect(i);
		double length = shownBeats(i);
		double first = v.start * length;
		double shown = v.width * length;
		float w = box.size.x;

		// Vertical lines: the finest division that isn't too crowded, with bars and beats brighter. With SYNC off
		// there are no beats, so there are none.
		bool beats = !module || module->lanes[i].sync;
		static const double STEPS[] = {1.0 / 16, 1.0 / 4, 1, 4, 16, 64};
		double step = 64;
		for (double s : STEPS) {
			if (s / shown * w >= 8.0) {
				step = s;
				break;
			}
		}
		for (int k = (int) std::ceil(first / step - 1e-9); beats && k * step <= first + shown; k++) {
			double beat = k * step;
			float x = (beat - first) / shown * w;
			bool bar = std::fmod(beat, BEATS_PER_BAR) < 1e-9;
			bool whole = std::fmod(beat, 1.0) < 1e-9;
			unsigned char c = bar ? 0x55 : whole ? 0x35 : 0x22;
			line(vg, x, r.pos.y, x, r.getBottom(), nvgRGB(c, c, c), 0.8f);
			// Number the bars, or the beats too once there is room.
			bool label = (bar && std::max(step, 4.0) / shown * w >= 22.0) || (whole && 1.0 / shown * w >= 40.0);
			if (isExpanded() && label && beat < length - 1e-9 && x < w - 40.f) {
				int b = (int) std::round(beat);
				std::string s = bar ? string::f("%d", b / 4 + 1) : string::f("%d.%d", b / 4 + 1, b % 4 + 1);
				text(vg, x + 3.f, r.getBottom() - 1.f, s, 9.f, nvgRGB(0xa0, 0xa0, 0xa0), NVG_ALIGN_LEFT | NVG_ALIGN_BOTTOM);
			}
		}

		// Horizontal lines: 8 divisions of the range (4 in a small lane), finer when zoomed in.
		int divisions = isExpanded() ? 8 : 4;
		while (divisions * v.height < (isExpanded() ? 7.9f : 3.9f))
			divisions *= 2;
		bool bipolar = module && module->lanes[i].bipolar;
		for (int k = (int) std::ceil(v.bottom * divisions - 1e-4f); k <= (v.bottom + v.height) * divisions + 1e-4f; k++) {
			float height = float(k) / divisions;
			float y = yOf(height, v, r);
			bool zeroLine = bipolar && 2 * k == divisions;
			line(vg, 0, y, w, y, zeroLine ? nvgRGB(0xb0, 0xb0, 0xb0) : nvgRGB(0x2c, 0x2c, 0x2c), zeroLine ? 1.f : 0.8f);
			bool ends = k == 0 || k == divisions;
			if (isExpanded() || ends || zeroLine) {
				float volts = module ? module->heightToVolts(i, height) : 5.f * height;
				if (std::fabs(volts) < 0.0005f)
					volts = 0.f;
				std::string s = string::f(volts > 0.f ? "+%.3g V" : "%.3g V", volts);
				float labelY = clamp(y - 5.f, r.pos.y + 4.f, r.getBottom() - 5.f);
				text(vg, w - 3.f, labelY, s, 8.5f, nvgRGB(0xb0, 0xb0, 0xb0), NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
			}
		}
	}

	/** A few shapes for the module browser, where there is no module. */
	static float demoHeight(int i, float t) {
		switch (i) {
			case 0: return 0.5f + 0.32f * std::sin(2 * M_PI * t) + 0.13f * std::sin(6 * M_PI * t + 1.f);
			case 1: { float p = std::fmod(t * 4.f, 1.f); return p < 0.12f ? p / 0.12f * 0.9f : 0.9f * std::exp(-(p - 0.12f) * 4.f); }
			case 2: return 0.1f + 0.8f * std::fabs(2.f * std::fmod(t * 8.f, 1.f) - 1.f);
			default: return 0.5f - 0.4f * std::cos(2 * M_PI * t * t);
		}
	}

	/** A lane's shape. While DEPTH or the amplitude CV is changing it, the bright line is what comes out, and the
	drawing stays faintly behind it. */
	void drawWave(NVGcontext* vg, int i, float width) {
		float gain = module ? module->lanes[i].gain : 1.f;
		bool changed = std::fabs(gain - 1.f) > 0.001f;
		drawShape(vg, i, width, 1.f, changed ? 0.3f : 1.f);
		if (changed)
			drawShape(vg, i, width, gain, 1.f);
	}

	/** The dots' size and distance apart, for a line 1 wide. */
	static constexpr float DOT_RADIUS = 0.68f;
	static constexpr float DOT_SPACING = 2.5f;

	/** A stretch of a lane's shape that is all drawn the same way, and the points it goes through. */
	std::vector<Vec> stretch;
	std::vector<int> stretchPoints;

	/** Draws the stretch: a line, or dots for what is being recorded. */
	void drawStretch(NVGcontext* vg, int i, float width, NVGcolor color, bool dotted) {
		if (stretch.empty())
			return;
		nvgBeginPath(vg);
		if (!dotted) {
			nvgMoveTo(vg, stretch[0].x, stretch[0].y);
			for (size_t n = 1; n < stretch.size(); n++)
				nvgLineTo(vg, stretch[n].x, stretch[n].y);
			nvgLineJoin(vg, NVG_ROUND);
			nvgStrokeColor(vg, color);
			nvgStrokeWidth(vg, width);
			nvgStroke(vg);
			return;
		}
		// Count the dots from the end that stays put while the other one grows, or they would crawl along.
		int start = module->markStart;
		bool inside = stretchPoints.front() <= start && start <= stretchPoints.back();
		float total = 0.f, fixed = 0.f;
		for (size_t n = 1; n < stretch.size(); n++) {
			total += stretch[n].minus(stretch[n - 1]).norm();
			if (inside && stretchPoints[n] <= start)
				fixed = total;
		}
		if (!inside && module->lanes[i].direction == Longhand::BACKWARD)
			fixed = total;
		// A very busy shape gets fewer dots, to keep drawing quick.
		float spacing = std::max(DOT_SPACING * width, total / 1000.f);
		float next = std::fmod(fixed, spacing), done = 0.f;
		if (stretch.size() == 1)
			nvgCircle(vg, stretch[0].x, stretch[0].y, DOT_RADIUS * width);
		for (size_t n = 1; n < stretch.size(); n++) {
			Vec step = stretch[n].minus(stretch[n - 1]);
			float length = step.norm();
			for (; next < done + length; next += spacing) {
				Vec p = stretch[n - 1].plus(step.mult((next - done) / length));
				nvgCircle(vg, p.x, p.y, DOT_RADIUS * width);
			}
			done += length;
		}
		nvgFillColor(vg, color);
		nvgFill(vg);
	}

	/** Draws a lane's shape. The part being recorded is dotted until the recording is finished. */
	void drawShape(NVGcontext* vg, int i, float width, float gain, float alpha) {
		View v = viewOf(i);
		Rect r = laneRect(i);
		int columns = (int) box.size.x;
		double count = shownBeats(i) * POINTS_PER_BEAT;
		int total = clamp((int) std::ceil(count - 1e-6), 1, MAX_POINTS);
		// Past the old end of the lane, only show what has been recorded.
		if (module && module->recordingOpen(i))
			total = clamp(std::max((int) std::ceil(module->recBase * POINTS_PER_BEAT - 1e-6), module->recTop + 1), 1, total);
		double first = v.start * count;
		double perColumn = v.width * count / columns;

		NVGcolor color = nvgTransRGBAf(LANE_COLORS[i], alpha);
		bool recording = isRecording(i);
		uint32_t mark = module ? module->markNow.load() : 0;
		auto isNew = [&](int k) {
			return recording && module->marks[k] == mark;
		};
		bool dotted = false;
		stretch.clear();
		stretchPoints.clear();
		auto point = [&](float x, float height, int k) {
			if (isNew(k) != dotted) {
				drawStretch(vg, i, width, color, dotted);
				stretch.clear();
				stretchPoints.clear();
				dotted = !dotted;
			}
			stretch.push_back(Vec(x, yOf(height, v, r)));
			stretchPoints.push_back(k);
		};
		if (!module) {
			for (int c = 0; c <= columns; c += 2)
				point(c, demoHeight(i, float(c) / columns), 0);
		}
		else if (perColumn <= 1.0) {
			const std::vector<float>& points = module->lanes[i].points;
			int end = std::min((int) std::ceil(first + v.width * count) + 1, total - 1);
			for (int k = std::max((int) first - 1, 0); k <= end; k++)
				point((k - first) / perColumn, module->voltsToHeight(i, points[k], gain), k);
		}
		else {
			// Several points per pixel: draw each column's lowest and highest, so no peak is lost.
			const std::vector<float>& points = module->lanes[i].points;
			for (int c = 0; c < columns; c++) {
				int a = (int) (first + c * perColumn);
				int b = std::min((int) (first + (c + 1) * perColumn) + 1, total);
				if (a >= b)
					break;
				// Where the recording meets the old shape, keep to one or the other.
				int end = a + 1;
				while (end < b && isNew(end) == isNew(a))
					end++;
				b = end;
				float lo = points[a], hi = points[a];
				for (int k = a; k < b; k++) {
					lo = std::min(lo, points[k]);
					hi = std::max(hi, points[k]);
				}
				lo = module->voltsToHeight(i, lo, gain);
				hi = module->voltsToHeight(i, hi, gain);
				bool rising = points[b - 1] >= points[a];
				point(c, rising ? lo : hi, a);
				point(c + 0.5f, rising ? hi : lo, a);
			}
		}
		drawStretch(vg, i, width, color, dotted);
	}

	void drawPlayhead(NVGcontext* vg, int i) {
		// During the count-in, only the numbers move. The recording lane's cursor waits where it will start.
		if (!module || (module->recState == Longhand::REC_COUNT_IN && i != module->recLane))
			return;
		if (module->isEmpty(i) && !isRecording(i))
			return;
		View v = viewOf(i);
		Rect r = laneRect(i);
		double x = (module->lanes[i].position / shownBeats(i) - v.start) / v.width * box.size.x;
		if (x < 0.0 || x > box.size.x)
			return;
		bool recording = isRecording(i);
		line(vg, x, r.pos.y, x, r.getBottom(), recording ? COLOR_REC : nvgRGB(0xff, 0xff, 0xff), recording ? 1.6f : 1.f);
	}

	void drawMarkers(NVGcontext* vg, int i) {
		// The module browser's preview has no module.
		if (!module)
			return;
		Rect r = laneRect(i);
		for (int n = 0; n < MAX_TRIGGERS; n++) {
			if (module->triggers[n].lane != i)
				continue;
			for (int k = 0; k < MAX_MARKERS; k++) {
				float x = markerX(n, k);
				if (x < 0.f)
					continue;
				line(vg, x, r.pos.y - 2.f, x, r.getBottom() + 2.f, nvgTransRGBAf(LANE_COLORS[i], 0.6f), 1.f);
				// Clear of the beat numbers below it and the voltages to its right.
				bool left = x > box.size.x - 45.f;
				text(vg, left ? std::min(x - 2.f, box.size.x - 24.f) : x + 2.f, r.getBottom() - (isExpanded() ? 17.f : 6.f),
					Longhand::triggerName(n) + std::to_string(k + 1), 8.f, LANE_COLORS[i],
					(left ? NVG_ALIGN_RIGHT : NVG_ALIGN_LEFT) | NVG_ALIGN_MIDDLE);
			}
		}
	}

	void drawLaneInfo(NVGcontext* vg, int i) {
		Rect r = laneRect(i);
		float y = r.pos.y + (isExpanded() ? 9.f : 6.f);
		text(vg, 5.f, y, string::f("%d", i + 1), isExpanded() ? 15.f : 11.f, LANE_COLORS[i], NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
		if (!module)
			return;
		std::string s = upper(module->lengthText(i)) + "   " + module->speedText(i);
		NVGcolor color = nvgRGB(0x9a, 0x9a, 0x9a);
		if (isRecording(i)) {
			double p = module->lanes[i].position;
			s = "RECORDING   " + (module->lanes[i].sync ? string::f("%d.%d", (int) p / BEATS_PER_BAR + 1, (int) p % BEATS_PER_BAR + 1) : timeText(p));
			color = COLOR_REC;
		}
		text(vg, 20.f, y, s, 9.f, color, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
	}

	void drawClearButton(NVGcontext* vg, int i) {
		if (isRecording(i))
			return;
		Rect r = clearRect(i);
		bool hovered = r.contains(hoverPos);
		nvgBeginPath(vg);
		nvgRoundedRect(vg, r.pos.x, r.pos.y, r.size.x, r.size.y, 2.f);
		nvgFillColor(vg, hovered ? nvgRGB(0xdd, 0xdd, 0xdd) : nvgRGB(0x22, 0x22, 0x22));
		nvgFill(vg);
		nvgStrokeColor(vg, nvgRGB(0x77, 0x77, 0x77));
		nvgStrokeWidth(vg, 0.8f);
		nvgStroke(vg);
		Vec c = r.getCenter();
		text(vg, c.x, c.y + 0.5f, "CLEAR", 9.f, hovered ? nvgRGB(0, 0, 0) : nvgRGB(0xc0, 0xc0, 0xc0), NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
	}

	/** Words across the middle of a lane, about its LENGTH or SYNC. */
	void drawMessage(NVGcontext* vg, int i) {
		if (!module || isRecording(i))
			return;
		std::string s;
		NVGcolor color = nvgRGB(0xff, 0x8a, 0x68);
		if (module->lanes[i].syncWarning > 0.f) {
			s = "SYNC ON CLEARS THIS LANE. PRESS AGAIN";
		}
		else if (i == hintLane && system::getTime() < hintUntil) {
			s = "TURN UP LENGTH TO DRAW";
		}
		else if (module->isEmpty(i)) {
			s = "NO LENGTH YET. RECORD, OR TURN UP LENGTH";
			color = nvgRGB(0x80, 0x80, 0x80);
		}
		if (s.empty())
			return;
		float size = isExpanded() ? 24.f : 15.f;
		Vec c = laneRect(i).getCenter();
		nvgBeginPath(vg);
		nvgRect(vg, c.x - size * 11.5f, c.y - size * 0.75f, size * 23.f, size * 1.5f);
		nvgFillColor(vg, nvgRGBA(0x0b, 0x0b, 0x0b, 0xd8));
		nvgFill(vg);
		text(vg, c.x, c.y, s, size, color, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
	}

	/** The big count-in number, or what the module is waiting for. */
	void drawCountIn(NVGcontext* vg) {
		if (!module || module->recState != Longhand::REC_COUNT_IN)
			return;
		std::string s;
		float size = 90.f;
		if (module->waitingForClock()) {
			s = "WAITING FOR CLOCK";
			size = 30.f;
		}
		else if (!module->counting || module->beforeCount()) {
			s = "READY";
			size = 30.f;
		}
		else {
			s = std::to_string(module->countInNumber());
		}
		Rect r = laneRect(module->recLane);
		float y = isExpanded() ? box.size.y / 2 : r.getCenter().y;
		if (!isExpanded())
			size = std::min(size, 46.f);
		text(vg, box.size.x / 2, y, s, size, COLOR_REC, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
	}

	void draw(const DrawArgs& args) override {
		nvgBeginPath(args.vg);
		nvgRect(args.vg, 0, 0, box.size.x, box.size.y);
		nvgFillColor(args.vg, nvgRGB(0x0b, 0x0b, 0x0b));
		nvgFill(args.vg);
		nvgStrokeColor(args.vg, nvgRGB(0x77, 0x77, 0x77));
		nvgStrokeWidth(args.vg, 1.f);
		nvgStroke(args.vg);
	}

	/** Layer 1 stays bright when the room is dimmed. */
	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1)
			return;
		NVGcontext* vg = args.vg;
		nvgSave(vg);
		if (isExpanded()) {
			int sel = module->selected;
			nvgIntersectScissor(vg, 0, 0, box.size.x, box.size.y);
			drawGrid(vg, sel);
			drawWave(vg, sel, 2.2f);
			drawMarkers(vg, sel);
			drawPlayhead(vg, sel);
			drawLaneInfo(vg, sel);
			drawClearButton(vg, sel);
			drawMessage(vg, sel);
		}
		else {
			float h = box.size.y / NUM_LANES;
			for (int i = 0; i < NUM_LANES; i++) {
				nvgSave(vg);
				nvgIntersectScissor(vg, 0, i * h, box.size.x, h);
				drawGrid(vg, i);
				drawWave(vg, i, 1.7f);
				drawMarkers(vg, i);
				drawPlayhead(vg, i);
				drawLaneInfo(vg, i);
				drawClearButton(vg, i);
				drawMessage(vg, i);
				nvgRestore(vg);
				if (i > 0)
					line(vg, 0, i * h, box.size.x, i * h, nvgRGB(0x88, 0x88, 0x88), 1.f);
			}
		}
		drawCountIn(vg);
		nvgRestore(vg);
	}
};


/** A trigger input's jack. It exists all along, but only shows while its trigger does. */
struct TriggerPort : PJ301MPort {
	void draw(const DrawArgs& args) override {
		Longhand* m = static_cast<Longhand*>(module);
		nvgSave(args.vg);
		if (m) {
			const Longhand::Trigger& t = m->triggers[portId - Longhand::TRIGGER_INPUT];
			// With one lane on the screen, the other lanes' jacks step back. They still work.
			if (m->expanded && t.lane != m->selected)
				nvgGlobalAlpha(args.vg, 0.18f);
		}
		PJ301MPort::draw(args);
		if (m && m->triggers[portId - Longhand::TRIGGER_INPUT].active) {
			// The lane's color, over the jack's rim so that neighbors can sit side by side.
			nvgBeginPath(args.vg);
			nvgCircle(args.vg, box.size.x / 2, box.size.y / 2, 10.7f);
			nvgStrokeColor(args.vg, LANE_COLORS[m->triggers[portId - Longhand::TRIGGER_INPUT].lane]);
			nvgStrokeWidth(args.vg, 3.f);
			nvgStroke(args.vg);
			DrawScreen::text(args.vg, box.size.x / 2, box.size.y / 2, Longhand::triggerName(portId - Longhand::TRIGGER_INPUT), 8.f,
				nvgRGB(0xff, 0xff, 0xff), NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		}
		nvgRestore(args.vg);
	}

	void appendContextMenu(Menu* menu) override {
		Longhand* m = static_cast<Longhand*>(module);
		int n = portId - Longhand::TRIGGER_INPUT;
		if (!m || !m->triggers[n].active)
			return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Remove this trigger input", "", [=]() { removeTrigger(m, n); }));
	}
};


/** The bar above the screen. Its right-click menu adds trigger inputs that send the selected lane to
that spot, and child markers to the ones it has. Jacks sit along the top; the strip along the bottom
holds a handle for each marker, and stays clear so there is always somewhere to click. */
struct TriggerBar : OpaqueWidget {
	static constexpr float REACH = 4.f;

	DrawScreen* screen;
	float jackHeight;  // the part of the bar above the strip
	std::vector<TriggerPort*> ports;

	// The marker being dragged.
	Marker dragged;
	bool moved = false;
	float dragX = 0.f;
	Longhand::Triggers beforeDrag;

	void step() override {
		OpaqueWidget::step();
		if (!screen->module)
			return;
		for (int n = 0; n < (int) ports.size(); n++) {
			const Longhand::Trigger& t = screen->module->triggers[n];
			// Loading a preset can take away a trigger that has a cable. Leave its jack until it is unplugged.
			ports[n]->setVisible(t.active || screen->module->inputs[Longhand::TRIGGER_INPUT + n].isConnected());
			Vec center = box.pos.plus(Vec(t.jack * box.size.x, jackHeight / 2));
			ports[n]->box.pos = center.minus(ports[n]->box.size.div(2));
		}
	}

	void onButton(const ButtonEvent& e) override {
		Longhand* module = screen->module;
		if (!module || e.action != GLFW_PRESS) {
			OpaqueWidget::onButton(e);
			return;
		}
		Marker near = e.pos.y >= jackHeight ? screen->markerNear(e.pos.x, REACH) : Marker();
		if (e.button == GLFW_MOUSE_BUTTON_RIGHT) {
			openMenu(near, module->selected, module->snapMarker(module->selected, screen->beatsAt(module->selected, e.pos.x)));
			e.consume(this);
		}
		else if (e.button == GLFW_MOUSE_BUTTON_LEFT) {
			beforeDrag = module->triggers;
			dragged = near;
			screen->held = near.found();
			moved = false;
			if (near.found())
				dragX = screen->markerX(near.trigger, near.index);
			e.consume(this);
		}
		else {
			OpaqueWidget::onButton(e);
		}
	}

	void openMenu(Marker near, int lane, double beats) {
		Longhand* module = screen->module;
		Menu* menu = createMenu();
		if (near.found()) {
			appendMarkerMenu(menu, module, near);
			menu->addChild(new MenuSeparator);
		}
		menu->addChild(createMenuLabel(string::f("Lane %d at %s", lane + 1, module->placeText(lane, beats).c_str())));
		// Without a length there is nowhere to put a marker.
		bool empty = module->isEmpty(lane);
		int used = 0;
		for (const Longhand::Trigger& t : module->triggers)
			used += t.active;
		menu->addChild(createMenuItem("Add trigger input here", empty ? "no length" : used < MAX_TRIGGERS ? "" : "all in use", [=]() {
			Longhand::Triggers before = module->triggers;
			if (module->addTrigger(lane, beats) >= 0)
				APP->history->push(triggersAction(module, "add trigger input", before));
		}, empty || used >= MAX_TRIGGERS));
		for (int n = 0; n < MAX_TRIGGERS; n++) {
			const Longhand::Trigger& t = module->triggers[n];
			if (!t.active || t.lane != lane)
				continue;
			bool full = t.count >= MAX_MARKERS;
			std::string next = Longhand::triggerName(n) + std::to_string(t.count + 1);
			menu->addChild(createMenuItem("Add child marker to trigger " + Longhand::triggerName(n), full ? "full" : next, [=]() {
				Longhand::Triggers before = module->triggers;
				if (module->addMarker(n, beats))
					APP->history->push(triggersAction(module, "add child marker", before));
			}, empty || full));
		}
		menu->addChild(new MenuSeparator);
		appendMarkerSnap(menu, module, !module->lanes[lane].sync);
		menu->addChild(createSubmenuItem("Clear triggers and markers", "", [=](Menu* menu) {
			auto count = [=](int lane) {
				int n = triggersOn(module, lane).size();
				return n == 0 ? std::string("none") : string::f(n == 1 ? "%d input" : "%d inputs", n);
			};
			for (int i = 0; i < NUM_LANES; i++)
				menu->addChild(createMenuItem(string::f("Lane %d", i + 1), count(i), [=]() { clearTriggers(module, i); }, triggersOn(module, i).empty()));
			menu->addChild(new MenuSeparator);
			menu->addChild(createMenuItem("Every lane", count(-1), [=]() { clearTriggers(module, -1); }, triggersOn(module, -1).empty()));
		}, used == 0));
	}

	void onDragMove(const DragMoveEvent& e) override {
		Longhand* module = screen->module;
		if (!module || !dragged.found() || e.button != GLFW_MOUSE_BUTTON_LEFT || e.mouseDelta.x == 0.f)
			return;
		dragX += e.mouseDelta.x / getAbsoluteZoom();
		Longhand::Trigger& t = module->triggers[dragged.trigger];
		double beats = module->snapMarker(t.lane, screen->beatsAt(t.lane, dragX));
		if (beats == t.beats[dragged.index])
			return;
		t.beats[dragged.index] = beats;
		moved = true;
	}

	void onDragEnd(const DragEndEvent& e) override {
		screen->held = false;
		if (screen->module && dragged.found() && moved)
			APP->history->push(triggersAction(screen->module, "move trigger marker", beforeDrag));
		dragged = Marker();
		moved = false;
	}

	void draw(const DrawArgs& args) override {
		NVGcontext* vg = args.vg;
		nvgBeginPath(vg);
		nvgRect(vg, 0, 0, box.size.x, box.size.y);
		nvgFillColor(vg, nvgRGB(0x16, 0x16, 0x16));
		nvgFill(vg);
		nvgBeginPath(vg);
		nvgRect(vg, 0, jackHeight, box.size.x, box.size.y - jackHeight);
		nvgFillColor(vg, nvgRGB(0x2c, 0x2c, 0x2c));
		nvgFill(vg);

		bool any = false;
		if (screen->module) {
			for (const Longhand::Trigger& t : screen->module->triggers)
				any = any || t.active;
		}
		if (!any) {
			DrawScreen::text(vg, box.size.x / 2, jackHeight / 2, "RIGHT-CLICK HERE TO ADD A TRIGGER INPUT", 9.f,
				nvgRGB(0x80, 0x80, 0x80), NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			return;
		}
		for (int n = 0; n < MAX_TRIGGERS; n++) {
			const Longhand::Trigger& t = screen->module->triggers[n];
			NVGcolor color = LANE_COLORS[t.lane];
			for (int k = 0; k < t.count; k++) {
				float x = screen->markerX(n, k);
				if (x < 0.f)
					continue;
				// The parent is joined to its jack, and its handle is solid. A child's is an outline.
				if (k == 0)
					DrawScreen::line(vg, t.jack * box.size.x, jackHeight / 2, x, jackHeight + 1.5f, color, 1.2f);
				nvgBeginPath(vg);
				nvgMoveTo(vg, x - 3.5f, jackHeight + 1.f);
				nvgLineTo(vg, x + 3.5f, jackHeight + 1.f);
				nvgLineTo(vg, x, box.size.y - 0.5f);
				nvgClosePath(vg);
				nvgFillColor(vg, k == 0 ? color : nvgRGB(0x16, 0x16, 0x16));
				nvgFill(vg);
				nvgStrokeColor(vg, color);
				nvgStrokeWidth(vg, 1.f);
				nvgStroke(vg);
			}
		}
	}
};


/** The bar under the screen. Drag it to scroll through time. */
struct DrawScrollBar : OpaqueWidget {
	DrawScreen* screen;

	void draw(const DrawArgs& args) override {
		DrawScreen::View v = screen->viewOf(screen->module ? screen->module->selected : 0);
		float w = std::max((float) v.width * box.size.x, 8.f);
		float x = v.width < 1.0 ? v.start / (1.0 - v.width) * (box.size.x - w) : 0.f;
		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0, 0, box.size.x, box.size.y, 2.f);
		nvgFillColor(args.vg, nvgRGB(0x22, 0x22, 0x22));
		nvgFill(args.vg);
		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, x, 0, w, box.size.y, 2.f);
		nvgFillColor(args.vg, nvgRGB(0x88, 0x88, 0x88));
		nvgFill(args.vg);
	}

	void onDragMove(const DragMoveEvent& e) override {
		if (!screen->module || e.button != GLFW_MOUSE_BUTTON_LEFT)
			return;
		DrawScreen::View v = screen->viewOf(screen->module->selected);
		screen->scrollTime(e.mouseDelta.x / getAbsoluteZoom() / box.size.x / v.width);
	}
};


/** A flat button showing a word or a symbol, filled with a colour while its setting is on. */
struct FaceButton : app::Switch {
	enum Icon { NONE, NOTE, RIGHT, LEFT, BOTH, PLAY, PAUSE, STOP, RECORD };
	struct Face {
		std::string text;
		Icon icon;
		bool on;
		NVGcolor color;
	};
	std::function<Face()> face;

	FaceButton() {
		momentary = true;
	}

	static void arrowHead(NVGcontext* vg, float x, float y, float dir) {
		nvgBeginPath(vg);
		nvgMoveTo(vg, x + dir * 4.f, y);
		nvgLineTo(vg, x, y - 3.5f);
		nvgLineTo(vg, x, y + 3.5f);
		nvgClosePath(vg);
		nvgFill(vg);
	}

	void draw(const DrawArgs& args) override {
		NVGcontext* vg = args.vg;
		Face f = face();
		nvgBeginPath(vg);
		nvgRoundedRect(vg, 0.5f, 0.5f, box.size.x - 1.f, box.size.y - 1.f, 3.f);
		nvgFillColor(vg, f.on ? f.color : nvgRGB(0x22, 0x22, 0x22));
		nvgFill(vg);
		nvgStrokeColor(vg, nvgRGB(0x88, 0x88, 0x88));
		nvgStrokeWidth(vg, 1.f);
		nvgStroke(vg);

		NVGcolor ink = f.on ? nvgRGB(0, 0, 0) : nvgRGB(0xdd, 0xdd, 0xdd);
		float x = box.size.x / 2, y = box.size.y / 2;
		nvgFillColor(vg, ink);
		nvgStrokeColor(vg, ink);
		nvgStrokeWidth(vg, 1.6f);
		switch (f.icon) {
			case NOTE:
				nvgBeginPath(vg);
				nvgEllipse(vg, x - 1.5f, y + 4.f, 3.f, 2.3f);
				nvgFill(vg);
				DrawScreen::line(vg, x + 1.f, y + 4.f, x + 1.f, y - 6.f, ink, 1.4f);
				break;
			case RIGHT:
			case LEFT:
			case BOTH:
				DrawScreen::line(vg, x - 4.f, y, x + 4.f, y, ink, 1.6f);
				if (f.icon != LEFT)
					arrowHead(vg, x + 3.f, y, 1.f);
				if (f.icon != RIGHT)
					arrowHead(vg, x - 3.f, y, -1.f);
				break;
			case PLAY:
				nvgBeginPath(vg);
				nvgMoveTo(vg, x - 4.f, y - 5.f);
				nvgLineTo(vg, x + 5.f, y);
				nvgLineTo(vg, x - 4.f, y + 5.f);
				nvgClosePath(vg);
				nvgFill(vg);
				break;
			case PAUSE:
				nvgBeginPath(vg);
				nvgRect(vg, x - 4.5f, y - 4.5f, 3.f, 9.f);
				nvgRect(vg, x + 1.5f, y - 4.5f, 3.f, 9.f);
				nvgFill(vg);
				break;
			case STOP:
				nvgBeginPath(vg);
				nvgRect(vg, x - 4.f, y - 4.f, 8.f, 8.f);
				nvgFill(vg);
				break;
			case RECORD:
				nvgBeginPath(vg);
				nvgCircle(vg, x, y, 4.5f);
				nvgFill(vg);
				break;
			default:
				DrawScreen::text(vg, x, y + 0.5f, f.text, LABEL_SIZE, ink, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		}
	}
};


/** The outline round the selected lane's controls. */
struct SelectedOutline : TransparentWidget {
	Longhand* module;

	void draw(const DrawArgs& args) override {
		int i = module ? module->selected : 0;
		for (Rect r : {Rect(Vec(2.f, 18.6f + 20 * i), Vec(58.f, 18.8f)), Rect(Vec(257.2f, 18.6f + 20 * i), Vec(71.f, 18.8f))}) {
			Vec pos = mm2px(r.pos), size = mm2px(r.size);
			nvgBeginPath(args.vg);
			nvgRoundedRect(args.vg, pos.x, pos.y, size.x, size.y, 6.f);
			// Coral, like the record controls: recording goes to this lane.
			nvgStrokeColor(args.vg, nvgRGB(0xff, 0x8a, 0x68));
			nvgStrokeWidth(args.vg, 2.6f);
			nvgStroke(args.vg);
		}
	}
};


/** The record knob. Its moves stay out of the undo history, so that Ctrl+Z after a recording undoes the
recording, not the last turn of the knob. */
struct RecordKnob : RoundLargeBlackKnob {
	void withoutHistory(std::function<void()> move) {
		history::State* h = APP->history;
		history::Action* last = h->actions.empty() ? NULL : h->actions.back();
		move();
		if (h->actions.empty() || h->actions.back() == last)
			return;
		history::ParamChange* change = dynamic_cast<history::ParamChange*>(h->actions.back());
		if (!change || !module || change->moduleId != module->id || change->paramId != paramId)
			return;
		h->actions.pop_back();
		h->actionIndex = h->actions.size();
		delete change;
	}
	void onDragEnd(const DragEndEvent& e) override {
		withoutHistory([&]() { RoundLargeBlackKnob::onDragEnd(e); });
	}
	void onHoverScroll(const HoverScrollEvent& e) override {
		withoutHistory([&]() { RoundLargeBlackKnob::onHoverScroll(e); });
	}
	void onLeave(const LeaveEvent& e) override {
		withoutHistory([&]() { RoundLargeBlackKnob::onLeave(e); });
	}
};


/** Points straight at the three labels around it. */
struct RecModeKnob : SmallKnob {
	RecModeKnob() {
		minAngle = -0.5f * M_PI;
		maxAngle = 0.5f * M_PI;
	}
};


struct LonghandWidget : ModuleWidget {
	static constexpr float SMALL_LABEL = 9.f;
	typedef FaceButton::Face Face;

	void label(float xMm, float yMm, std::string text, float size = SMALL_LABEL) {
		addPanelArt(this, new PanelLabel(Vec(xMm, yMm), text, size));
	}
	void knob(float xMm, float yMm, int param) {
		addParam(createParamCentered<SmallKnob>(mm2px(Vec(xMm, yMm)), module, param));
	}
	DetentKnob* detentKnob(float xMm, float yMm, int param, std::function<float(float)> detent) {
		DetentKnob* k = createParamCentered<DetentKnob>(mm2px(Vec(xMm, yMm)), module, param);
		k->detent = detent;
		addParam(k);
		return k;
	}
	void jackIn(float xMm, float yMm, int input) {
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(xMm, yMm)), module, input));
	}
	FaceButton* button(float xMm, float yMm, float widthMm, int param, std::function<Face()> face) {
		FaceButton* b = createParam<FaceButton>(Vec(), module, param);
		b->box.size = mm2px(Vec(widthMm, 7.2f));
		b->box.pos = mm2px(Vec(xMm, yMm)).minus(b->box.size.div(2));
		b->face = face;
		addParam(b);
		return b;
	}

	LonghandWidget(Longhand* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Longhand.svg")));
		addScrews(this);
		label(165.1f, 6.f, "LONGHAND", TITLE_SIZE);

		SelectedOutline* outline = new SelectedOutline;
		outline->module = module;
		outline->box.size = box.size;
		addChild(outline);

		// A row of controls on each side of every lane.
		const float headerY = 14.6f;
		const float xSelect = 8.f, xSpeed = 19.5f, xSync = 31.f, xDir = 42.5f, xLength = 54.f;
		const float xPolarity = 263.3f, xRange = 274.8f, xDepth = 285.8f, xAmp = 297.3f, xReset = 309.3f, xOut = 321.2f;
		label(xSpeed, headerY, "SPEED");
		label(xSync, headerY, "SYNC");
		label(xDir, headerY, "DIR");
		label(xLength, headerY, "LENGTH");
		label(xPolarity, headerY, "BI/UNI");
		label(xRange, headerY, "RANGE");
		label(xDepth, headerY, "DEPTH");
		label(xAmp, headerY, "AMP CV");
		label(xReset, headerY, "RESET");
		label(xOut, headerY, "OUT");
		for (int i = 0; i < NUM_LANES; i++) {
			float y = 28.f + 20.f * i;
			button(xSelect, y, 8.4f, Longhand::SELECT_PARAM + i, [=]() {
				return Face{string::f("%d", i + 1), FaceButton::NONE, module ? module->selected == i : i == 0, LANE_COLORS[i]};
			});
			detentKnob(xSpeed, y, Longhand::SPEED_PARAM + i, [=](float x) { return module->speedDetent(i, x); });
			button(xSync, y, 8.4f, Longhand::SYNC_PARAM + i, [=]() {
				// Flashes while it waits for a second press.
				bool on = !module || module->lanes[i].sync || (module->lanes[i].syncWarning > 0.f && std::fmod(system::getTime(), 0.5) < 0.25);
				return Face{"", FaceButton::NOTE, on, COLOR_CREAM};
			});
			button(xDir, y, 8.4f, Longhand::DIR_PARAM + i, [=]() {
				int d = module ? module->lanes[i].direction : 0;
				return Face{"", d == Longhand::FORWARD ? FaceButton::RIGHT : d == Longhand::BACKWARD ? FaceButton::LEFT : FaceButton::BOTH, true, COLOR_CREAM};
			});
			detentKnob(xLength, y, Longhand::LENGTH_PARAM + i, [=](float x) { return module->lengthDetentOf(i, x); });
			button(xPolarity, y, 8.4f, Longhand::POLARITY_PARAM + i, [=]() {
				bool bipolar = module && module->lanes[i].bipolar;
				return Face{bipolar ? "BI" : "UNI", FaceButton::NONE, true, COLOR_CREAM};
			});
			button(xRange, y, 10.f, Longhand::RANGE_PARAM + i, [=]() {
				bool bipolar = module && module->lanes[i].bipolar;
				int volts = module ? (int) module->rangeVolts(i) : 5;
				return Face{string::f(bipolar ? "\u00b1%d V" : "%d V", volts), FaceButton::NONE, false, COLOR_CREAM};
			})->momentary = false;
			knob(xDepth, y, Longhand::DEPTH_PARAM + i);
			jackIn(xAmp, y, Longhand::AMP_INPUT + i);
			jackIn(xReset, y, Longhand::LANE_RESET_INPUT + i);
			addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(xOut, y)), module, Longhand::LANE_OUTPUT + i));
		}

		DrawScreen* screen = new DrawScreen;
		screen->module = module;
		screen->box.pos = mm2px(Vec(62.f, 21.8f));
		screen->box.size = mm2px(Vec(193.2f, 76.2f));
		addChild(screen);
		TriggerBar* triggerBar = new TriggerBar;
		triggerBar->screen = screen;
		triggerBar->box.pos = mm2px(Vec(62.f, 11.2f));
		triggerBar->box.size = mm2px(Vec(193.2f, 10.6f));
		triggerBar->jackHeight = mm2px(8.2f);
		addChild(triggerBar);
		for (int n = 0; n < MAX_TRIGGERS; n++) {
			TriggerPort* port = createInput<TriggerPort>(Vec(), module, Longhand::TRIGGER_INPUT + n);
			port->hide();
			addInput(port);
			triggerBar->ports.push_back(port);
		}
		DrawScrollBar* bar = new DrawScrollBar;
		bar->screen = screen;
		bar->box.pos = mm2px(Vec(62.f, 99.1f));
		bar->box.size = mm2px(Vec(193.2f, 2.4f));
		addChild(bar);

		// Shared controls along the bottom.
		const float labelY = 106.4f, y = 114.7f;
		label(10.f, labelY, "CLOCK");
		jackIn(10.f, y, Longhand::CLOCK_INPUT);
		label(24.f, labelY, "RESET");
		jackIn(24.f, y, Longhand::RESET_INPUT);
		label(38.f, labelY, "BPM");
		detentKnob(38.f, y, Longhand::BPM_PARAM, [](float x) { return std::round(x); })->idle = [=]() {
			return std::none_of(module->lanes, module->lanes + NUM_LANES, [](const Longhand::Lane& lane) { return lane.sync; });
		};
		label(52.f, labelY, "CLICK");
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(52.f, y)), module, Longhand::CLICK_OUTPUT));

		label(69.f, labelY, "PLAY");
		button(69.f, y, 10.f, Longhand::PLAY_PARAM, [=]() {
			// Shows what a press will do. Green while playing.
			bool playing = !module || module->running;
			return Face{"", playing ? FaceButton::PAUSE : FaceButton::PLAY, playing, COLOR_PLAY};
		});
		label(82.f, labelY, "STOP");
		button(82.f, y, 10.f, Longhand::STOP_PARAM, [=]() {
			return Face{"", FaceButton::STOP, module && !module->running && module->stopped, nvgRGB(0xff, 0xff, 0xff)};
		});
		label(95.f, labelY, "REC");
		button(95.f, y, 10.f, Longhand::REC_PARAM, [=]() {
			// Flashes until recording starts, then stays lit.
			bool on = module && (module->recState == Longhand::REC_ON
				|| (module->recState == Longhand::REC_COUNT_IN && std::fmod(system::getTime(), 0.5) < 0.25));
			return Face{"", FaceButton::RECORD, on, COLOR_REC};
		});

		label(119.f, 110.6f, "RECORD", LABEL_SIZE);
		label(119.f, 114.8f, "KNOB", LABEL_SIZE);
		addParam(createParamCentered<RecordKnob>(mm2px(Vec(135.f, 112.3f)), module, Longhand::RECORD_KNOB_PARAM));
		label(161.f, labelY, "COUNT-IN");
		button(161.f, y, 15.f, Longhand::COUNT_IN_PARAM, [=]() {
			bool on = module && module->countIn;
			return Face{!on ? "OFF" : module->countInBars == 1 ? "1 BAR" : "2 BARS", FaceButton::NONE, on, COLOR_CREAM};
		});
		label(183.f, 110.6f, "RECORD", LABEL_SIZE);
		label(183.f, 114.8f, "MODE", LABEL_SIZE);
		label(199.f, y, "ONCE");
		label(208.5f, labelY, "LOOP");
		label(218.f, y, "OPEN");
		addParam(createParamCentered<RecModeKnob>(mm2px(Vec(208.5f, y)), module, Longhand::REC_MODE_PARAM));

		label(244.f, labelY, "ZOOM TIME");
		knob(244.f, y, Longhand::ZOOM_TIME_PARAM);
		label(265.5f, labelY, "ZOOM VOLTS");
		knob(265.5f, y, Longhand::ZOOM_VOLTS_PARAM);
		label(286.f, labelY, "SCROLL");
		knob(286.f, y, Longhand::SCROLL_PARAM);
		label(310.f, labelY, "VIEW");
		button(310.f, y, 17.f, Longhand::VIEW_PARAM, [=]() {
			return Face{module && module->expanded ? "1 LANE" : "4 LANES", FaceButton::NONE, true, COLOR_CREAM};
		});

		stripForPanelBaking(this);
	}

	// ---- Menu -----------------------------------------------------------------------------------

	/** Space plays or pauses, S stops and R records, on their own only: Ctrl+S and the like are Rack's. */
	static int transportKey(int key, const std::string& keyName, int mods) {
		if (mods & RACK_MOD_MASK)
			return Longhand::KEY_NONE;
		if (key == GLFW_KEY_SPACE)
			return Longhand::KEY_PLAY;
		if (keyName == "s")
			return Longhand::KEY_STOP;
		if (keyName == "r")
			return Longhand::KEY_REC;
		return Longhand::KEY_NONE;
	}

	/** Rack sends keys to the module under the mouse, also while one of its knobs is being turned. */
	void onHoverKey(const HoverKeyEvent& e) override {
		ModuleWidget::onHoverKey(e);
		Longhand* module = getModule<Longhand>();
		if (e.isConsumed() || !module || module->isBypassed())
			return;
		int key = transportKey(e.key, e.keyName, e.mods);
		if (key == Longhand::KEY_NONE || (e.action != GLFW_PRESS && e.action != GLFW_REPEAT))
			return;
		// Holding a key down counts once.
		if (e.action == GLFW_PRESS)
			module->keysPressed |= key;
		e.consume(this);
	}

	void step() override {
		pushRecording(getModule<Longhand>());
		ModuleWidget::step();
	}

	/** Runs an edit to the module's data as one undoable step. */
	static void undoable(Longhand* module, std::string name, std::function<void()> edit) {
		history::ModuleChange* h = new history::ModuleChange;
		h->name = name;
		h->moduleId = module->id;
		h->oldModuleJ = APP->engine->moduleToJson(module);
		edit();
		h->newModuleJ = APP->engine->moduleToJson(module);
		APP->history->push(h);
	}

	/** Puts a saved shape in a lane, with its length and range. One in time, not beats, turns the lane's SYNC
	off. One in beats is taken as time if the lane has SYNC off already. */
	static bool loadShape(Longhand* module, int i, json_t* root) {
		if (!module->shapeFromJson(i, root))
			return false;
		Longhand::Lane& lane = module->lanes[i];
		double beats = json_number_value(json_object_get(root, "beats"));
		bool free = json_boolean_value(json_object_get(root, "free")), wasFree = !lane.sync;
		lane.sync = !free;
		lane.syncWarning = 0.f;
		lane.content = free ? clampBeats(json_number_value(json_object_get(root, "content")), 0.0, MAX_UNITS) : 0.0;
		if (free && lane.content <= 0.0) {
			module->params[Longhand::LENGTH_PARAM + i].setValue(0.f);
			lane.exactBeats = 0.0;
		}
		else if (beats > 0.0) {
			module->setLength(i, beats);
		}
		if (wasFree && !free)
			module->freeLane(i, module->secondsPerBeat(), module->params[Longhand::SPEED_PARAM + i].getValue());
		if (free || wasFree)
			module->restartLane(i);
		return true;
	}

	static json_t* saveShape(Longhand* module, int i) {
		json_t* root = module->shapeToJson(i);
		json_object_set_new(root, "range", json_real(module->rangeVolts(i)));
		return root;
	}

	static void exportShape(Longhand* module, int i) {
		osdialog_filters* filters = osdialog_filters_parse("LFO shape:lfo");
		DEFER({osdialog_filters_free(filters);});
		char* pathC = osdialog_file(OSDIALOG_SAVE, NULL, string::f("Lane %d.lfo", i + 1).c_str(), filters);
		if (!pathC)
			return;
		std::string path = pathC;
		std::free(pathC);
		if (system::getExtension(path) != ".lfo")
			path += ".lfo";
		json_t* root = saveShape(module, i);
		DEFER({json_decref(root);});
		if (json_dump_file(root, path.c_str(), JSON_INDENT(2)) != 0)
			osdialog_message(OSDIALOG_WARNING, OSDIALOG_OK, "The shape could not be saved there.");
	}

	static void importShape(Longhand* module, int i) {
		osdialog_filters* filters = osdialog_filters_parse("LFO shape:lfo");
		DEFER({osdialog_filters_free(filters);});
		char* pathC = osdialog_file(OSDIALOG_OPEN, NULL, NULL, filters);
		if (!pathC)
			return;
		json_error_t error;
		json_t* root = json_load_file(pathC, 0, &error);
		std::free(pathC);
		bool ok = false;
		if (root) {
			undoable(module, "import LFO shape", [&]() { ok = loadShape(module, i, root); });
			json_decref(root);
		}
		if (!ok)
			osdialog_message(OSDIALOG_WARNING, OSDIALOG_OK, "That file isn't an LFO shape.");
	}

	void appendContextMenu(Menu* menu) override {
		Longhand* module = getModule<Longhand>();
		menu->addChild(new MenuSeparator);
		for (int i = 0; i < NUM_LANES; i++) {
			bool busy = module->recState == Longhand::REC_ON && module->recLane == i;
			menu->addChild(createSubmenuItem(string::f("Lane %d", i + 1), "", [=](Menu* menu) {
				menu->addChild(createSubmenuItem("Standard shapes", "", [=](Menu* menu) {
					appendStandardShapes(menu, module, i);
				}, busy));
				menu->addChild(createSubmenuItem("Copy shape to", "", [=](Menu* menu) {
					for (int to = 0; to < NUM_LANES; to++) {
						if (to == i)
							continue;
						menu->addChild(createMenuItem(string::f("Lane %d", to + 1), "", [=]() {
							json_t* shape = saveShape(module, i);
							undoable(module, "copy LFO shape", [&]() { loadShape(module, to, shape); });
							json_decref(shape);
						}, module->recState == Longhand::REC_ON && module->recLane == to));
					}
				}));
				menu->addChild(createMenuItem("Clear", "", [=]() {
					clearLane(module, i);
				}, busy));
				menu->addChild(createMenuItem("Import shape...", "", [=]() { importShape(module, i); }, busy));
				menu->addChild(createMenuItem("Export shape...", "", [=]() { exportShape(module, i); }));
			}));
		}
		static const std::vector<int> rates = {1, 2, 4, 24, 48};
		menu->addChild(createIndexSubmenuItem("Clock pulses per beat",
			{"1 (quarter notes)", "2 (eighth notes)", "4 (sixteenth notes)", "24 PPQN", "48 PPQN"},
			[=]() { return std::find(rates.begin(), rates.end(), module->pulsesPerBeat) - rates.begin(); },
			[=](size_t k) { module->setPulsesPerBeat(rates[k]); }));
		menu->addChild(createIndexSubmenuItem("Count-in length", {"1 measure", "2 measures"},
			[=]() { return module->countInBars - 1; },
			[=](size_t k) { module->countInBars = k + 1; }));
		menu->addChild(createIndexSubmenuItem("Snap start of recording to", SNAP_NAMES,
			[=]() { return snapIndex(module->recSnap); },
			[=](size_t k) { module->recSnap = SNAPS[k]; }));
		appendMarkerSnap(menu, module);
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Space: play or pause. S: stop. R: record."));
		menu->addChild(createMenuLabel("Drag: draw. Click: play from there. With SYNC off, turn up LENGTH first."));
		menu->addChild(createMenuLabel("Bar above the screen: right-click to add a trigger input or child marker. Drag a marker to move it, right-click it to remove it."));
		menu->addChild(createMenuLabel("Wheel: zoom time. Alt+wheel: zoom volts."));
		menu->addChild(createMenuLabel("Shift+wheel or Shift+drag: move the view."));
	}
};
