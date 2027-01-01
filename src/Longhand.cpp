// Four LFOs drawn freehand on a big screen, or recorded with a knob.
#include "house_style.hpp"
#include "free_time.hpp"
#include <osdialog.h>
#include <array>
#include <atomic>
#include <functional>


static const int NUM_LANES = 4;
/** Shapes are stored per beat, so LENGTH reveals or hides part of a lane without stretching it. */
static const int POINTS_PER_BEAT = 192;
static const int MAX_BEATS = 256;  // 64 bars of 4/4
/** A lane with SYNC off is counted in units of half a second instead of beats. It can have more of them. */
static const int MAX_POINTS = MAX_UNITS * POINTS_PER_BEAT;
static const int BEATS_PER_BAR = 4;
/** Trigger inputs the user can add above the screen, shared by all the lanes. */
static const int MAX_TRIGGERS = 16;
/** Places each of them can step through. */
static const int MAX_MARKERS = 16;
/** Space a trigger's jack takes up, as a fraction of the bar: 8.3 mm of 193.2 mm. */
static const float JACK_GAP = 8.3f / 193.2f;
static const float MAX_VOLTS = 10.f;
/** The settings of RANGE, in volts. */
static const int NUM_RANGES = 4;
static const float RANGES[NUM_RANGES] = {1.f, 2.f, 5.f, 10.f};
/** SPEED runs from /16 to x16, as a power of 2. */
static const float MAX_SPEED_OCTAVES = 4.f;
/** A reset this soon after a clock pulse belongs to that pulse, so the pulse is beat 1. Sequencers
often send both together, and one cable can arrive a sample or two late. */
static const float RESET_GRACE_SECONDS = 0.001f;

static const NVGcolor LANE_COLORS[NUM_LANES] = {
	nvgRGB(0x8f, 0xd6, 0xc2), nvgRGB(0xec, 0xc7, 0x66), nvgRGB(0xec, 0x93, 0x79), nvgRGB(0x9f, 0xb9, 0xea),
};
static const NVGcolor COLOR_PLAY = nvgRGB(0x3d, 0xdc, 0x84);
static const NVGcolor COLOR_REC = nvgRGB(0xff, 0x3b, 0x30);


/** What the snapping menus offer, in beats. */
static const std::vector<float> SNAPS = {0.25f, 0.5f, 1.f, 2.f, 4.f, 0.f};
static const std::vector<std::string> SNAP_NAMES = {"1/16 note", "1/8 note", "1/4 note", "1/2 note", "Whole note", "No snapping"};

static int snapIndex(float snap) {
	return std::find(SNAPS.begin(), SNAPS.end(), snap) - SNAPS.begin();
}

/** A saved setting, or no snapping if it isn't one of the choices. */
static float snapFromJson(json_t* j) {
	int k = snapIndex(json_number_value(j));
	return k < (int) SNAPS.size() ? SNAPS[k] : 0.f;
}

/** The first line of the grid at or after a beat. */
static double nextSnap(double beats, float snap) {
	return snap > 0.f ? std::ceil(beats / snap - 1e-9) * snap : beats;
}


/** Rack's clamp() has no double version. */
static double clampBeats(double x, double lo, double hi) {
	return std::max(lo, std::min(x, hi));
}

/** LENGTH knob position (log2 of beats) to a length: whole beats up to 4 bars, then whole bars. */
static double knobToBeats(float x) {
	double beats = std::pow(2.0, (double) x);
	if (beats < 4 * BEATS_PER_BAR)
		return std::max(1.0, std::round(beats));
	return std::min((double) MAX_BEATS, BEATS_PER_BAR * std::round(beats / BEATS_PER_BAR));
}

/** The knob position in the middle of the length that x gives. */
static float lengthDetent(float x) {
	return std::log2(knobToBeats(x));
}

static std::string beatsText(double beats) {
	double whole = std::round(beats);
	if (std::fabs(beats - whole) > 1e-6)
		return string::f("%.2f beats", beats);
	int n = (int) whole;
	if (n % BEATS_PER_BAR == 0)
		return string::f(n == BEATS_PER_BAR ? "%d bar" : "%d bars", n / BEATS_PER_BAR);
	return string::f(n == 1 ? "%d beat" : "%d beats", n);
}

static std::string upper(std::string s) {
	for (char& c : s)
		c = std::toupper(c);
	return s;
}


struct Longhand : Module {
	enum ParamId {
		ENUMS(SELECT_PARAM, NUM_LANES),
		ENUMS(SPEED_PARAM, NUM_LANES),
		ENUMS(SYNC_PARAM, NUM_LANES),
		ENUMS(DIR_PARAM, NUM_LANES),
		ENUMS(LENGTH_PARAM, NUM_LANES),
		ENUMS(POLARITY_PARAM, NUM_LANES),
		// These two were MIN and MAX. Patches from then are converted when they load.
		ENUMS(RANGE_PARAM, NUM_LANES),
		ENUMS(DEPTH_PARAM, NUM_LANES),
		BPM_PARAM,
		PLAY_PARAM,
		STOP_PARAM,
		REC_PARAM,
		RECORD_KNOB_PARAM,
		COUNT_IN_PARAM,
		// Not on the panel any more. They keep their places so that saved patches still load.
		OLD_REC_LENGTH_PARAM,
		OLD_REC_UNIT_PARAM,
		REC_MODE_PARAM,
		ZOOM_TIME_PARAM,
		ZOOM_VOLTS_PARAM,
		SCROLL_PARAM,
		VIEW_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		CLOCK_INPUT,
		RESET_INPUT,
		ENUMS(AMP_INPUT, NUM_LANES),
		ENUMS(LANE_RESET_INPUT, NUM_LANES),
		ENUMS(TRIGGER_INPUT, MAX_TRIGGERS),
		INPUTS_LEN
	};
	enum OutputId {
		CLICK_OUTPUT,
		ENUMS(LANE_OUTPUT, NUM_LANES),
		OUTPUTS_LEN
	};
	enum LightId {
		LIGHTS_LEN
	};

	enum Direction { FORWARD, BACKWARD, BACK_AND_FORTH, NUM_DIRECTIONS };
	enum RecordState { REC_OFF, REC_COUNT_IN, REC_ON };

	struct Lane {
		/** Volts at each point, as drawn. RANGE cuts off what is outside it, but only on the way out. */
		std::vector<float> points;
		bool sync = true;
		/** With SYNC off: how much has been recorded or drawn, in units, or 0 if it is empty. LENGTH can play
		less of it, and all the way down it plays all of it. */
		double content = 0.0;
		/** Seconds left to press SYNC again, when that will clear the lane. */
		float syncWarning = 0.f;
		bool bipolar = false;
		int direction = FORWARD;
		/** Recording open-ended without sync can leave a length the LENGTH knob can't name. It is used
		for as long as the knob stays where the recording put it. */
		double exactBeats = 0.0;
		float exactKnob = 0.f;

		/** The speed it is playing at. A synced lane takes up a new one on the next beat. */
		float octaves = 0.f;
		/** The length it is playing at, in beats. */
		double length = 0.0;
		/** Unsynced: beats travelled since the last reset. */
		double travelled = 0.0;
		/** Synced: the master beat at which this lane was at its start. */
		double origin = 0.0;
		/** Where the lane is reading, in beats, for the screen. */
		double position = 0.0;

		// Highest excursion from zero, for amplitude CV above 0 V. Measured a few points per sample.
		float peak = 0.f;
		float scanPeak = 0.f;
		int scanIndex = 0;
		bool scanning = true;
		double scannedBeats = 0.0;
		float scannedMin = 0.f, scannedMax = 0.f;
		/** What DEPTH and the amplitude CV are multiplying the shape by, also for the screen. */
		float gain = 1.f;

		void remeasure() {
			scanning = true;
			scanIndex = 0;
			scanPeak = 0.f;
		}
		void clear() {
			std::fill(points.begin(), points.end(), 0.f);
			content = 0.0;
			remeasure();
		}
	};
	Lane lanes[NUM_LANES];

	/** An input that makes a lane play from a chosen place: its parent marker, the first. Child markers
	can follow, and then each trigger goes to the next in the order they were added, and round again.
	Markers are exact; the jack sits as near above the parent as there was room for, and stays there
	when the view zooms. */
	struct Trigger {
		bool active = false;
		int lane = 0;
		int count = 1;
		double beats[MAX_MARKERS] = {};
		float jack = 0.f;  // along the bar, 0 to 1
	};
	typedef std::array<Trigger, MAX_TRIGGERS> Triggers;
	Triggers triggers;
	dsp::SchmittTrigger triggerIn[MAX_TRIGGERS];
	int nextMarker[MAX_TRIGGERS] = {};

	int selected = 0;
	bool expanded = false;
	bool running = true;
	/** When it isn't running: stopped, with the outputs at 0 V, or only paused. */
	bool stopped = false;
	bool countIn = false;
	/** How long the count-in is, 1 or 2. */
	int countInBars = 1;
	/** Recording goes on until REC is pressed. Past the end of the lane, it makes the lane longer. */
	/** What REC MODE is set to: once round the lane, round and round, or on past its end. */
	enum RecMode { MODE_ONCE, MODE_LOOP, MODE_OPEN };
	int recMode() {
		return (int) std::round(params[REC_MODE_PARAM].getValue());
	}
	/** Grids that the start of a recording and trigger markers snap to, in beats, or 0. */
	float recSnap = 0.f;
	float markerSnap = 0.f;
	/** A click on the screen asks for a lane to play from `seekBeats`. -1 when there is none. */
	std::atomic<int> seekLane{-1};
	double seekBeats = 0.0;
	float viewCenter = 0.5f;  // middle of the screen when zoomed in on voltage

	// The master beat counter, from CLOCK or the BPM knob.
	double master = 0.0;
	int64_t pulse = 0;           // the last clock pulse reached
	bool awaitPulse = false;     // hold until the next pulse, which is number `pulse`
	bool wasClocked = false;
	bool pulseSeen = false;
	float sincePulse = 1.f;
	float pulsePeriod = 0.5f;
	bool oddGap = false;
	int pulsesPerBeat = 1;

	// Recording.
	/** A lane as it was before a recording, for undo. */
	struct Take {
		int lane = 0;
		bool sync = true;
		double content = 0.0;
		/** Only put back along with SYNC. */
		float speedKnob = 0.f;
		Triggers triggers;
		std::vector<float> points = std::vector<float>(MAX_POINTS);
		float lengthKnob = 0.f;
		double exactBeats = 0.0;
		float exactKnob = 0.f;
	};
	Take beforeTake;
	/** Whether that was the SYNC button, which changes a lane's drawing too. */
	bool takeIsSync = false;
	/** Somewhere to work on a drawing. */
	std::vector<float> spare;
	/** Which recording last wrote each point of the lane being recorded, so that the screen can show the
	new part differently. */
	std::vector<uint32_t> marks;
	std::atomic<uint32_t> markNow{0};
	int markStart = -1;  // the first point this recording wrote
	/** Set when a recording starts. The panel then adds it to Rack's undo history. */
	std::atomic<bool> takeStarted{false};

	RecordState recState = REC_OFF;
	int recLane = 0;
	double recStart = 0.0;    // master beat where recording begins
	bool counting = false;    // whether there is a count-in before it
	int countBeats = BEATS_PER_BAR;  // and how long it is
	double countFrom = 0.0;    // master beat where the count starts
	double recPos = 0.0;      // beats recorded
	double recBeats = 0.0;    // beats to record: once round, or 0 until REC is pressed
	int64_t recPointsLeft = 0;
	bool recFirst = false;    // the first point is still to be written
	int recIndex = 0;         // last point written
	/** Open recording: at its end, the lane grows instead of going round. Not when playing backward, since
	that runs off the start. */
	bool recGrow = false;
	bool recReturning = false;  // back and forth, on the way back
	/** Recording with LENGTH all the way down. It always goes forward, and LENGTH is set when it ends. */
	bool recFromZero = false;
	int recDirection = FORWARD;  // the direction to go back to
	double recBase = 0.0;       // the length it had
	double recEnd = 0.0;        // how far past that the recording has got, in beats
	int recTop = -1;            // and the last point written there
	double recDistance = 0.0; // beats travelled at the last point written
	/** Master beats between which a lane's cursor is paused, for the count-in. */
	int holdLane = 0;
	double holdFrom = 0.0, holdUntil = 0.0;
	float recValue = 0.5f;    // smoothed record knob
	float recLast = 0.5f;

	// Count-in click.
	int64_t lastClickBeat = -1;
	float clickTime = 1.f;
	bool clickAccent = false;

	dsp::SchmittTrigger clockTrigger, resetTrigger, laneResetTrigger[NUM_LANES];
	dsp::BooleanTrigger buttons[PARAMS_LEN];
	dsp::ClockDivider buttonDivider;

	struct SpeedQuantity : ParamQuantity {
		std::string getDisplayValueString() override {
			Longhand* m = static_cast<Longhand*>(module);
			return m ? m->speedText(paramId - SPEED_PARAM) : "";
		}
		/** Accepts 2, x2, 0.5 and /2. */
		void setDisplayValueString(std::string s) override {
			bool divide = s.find('/') != std::string::npos;
			size_t digits = s.find_first_of("0123456789.");
			float v = digits == std::string::npos ? 0.f : std::atof(s.c_str() + digits);
			if (v > 0.f)
				setValue(divide ? -std::log2(v) : std::log2(v));
		}
	};
	struct LengthQuantity : ParamQuantity {
		std::string getDisplayValueString() override {
			Longhand* m = static_cast<Longhand*>(module);
			return m ? m->lengthText(paramId - LENGTH_PARAM) : "";
		}
		/** Accepts "3 beats"; a plain number is bars. With SYNC off, 1:23.456, or a number of seconds. */
		void setDisplayValueString(std::string s) override {
			Longhand* m = static_cast<Longhand*>(module);
			if (m && !m->lanes[paramId - LENGTH_PARAM].sync) {
				double units = unitsFromText(s);
				setValue(units > 0.0 ? unitsToKnob(units) : 0.f);
				return;
			}
			float v = std::atof(s.c_str());
			if (s.find("beat") == std::string::npos)
				v *= BEATS_PER_BAR;
			if (v > 0.f)
				setValue(std::log2(v));
		}
	};

	/** A place in a lane as bar, beat and hundredths of a beat. */
	static std::string placeName(double beats) {
		int beat = (int) beats;
		return string::f("%d.%d.%02d", beat / BEATS_PER_BAR + 1, beat % BEATS_PER_BAR + 1, (int) ((beats - beat) * 100));
	}

	/** The same, or a time if the lane has SYNC off. */
	std::string placeText(int i, double beats) {
		return lanes[i].sync ? placeName(beats) : timeText(beats);
	}

	/** Trigger inputs are lettered, and their markers numbered: A1, A2, B1. */
	static std::string triggerName(int n) {
		return std::string(1, (char) ('A' + n));
	}

	/** Names a trigger input by what it does, for its tooltip. */
	struct TriggerInfo : PortInfo {
		const Trigger& trigger() {
			return static_cast<Longhand*>(module)->triggers[portId - TRIGGER_INPUT];
		}
		std::string getName() override {
			return trigger().active ? "Trigger " + triggerName(portId - TRIGGER_INPUT) : "Unused trigger";
		}
		std::string getDescription() override {
			const Trigger& t = trigger();
			if (!t.active)
				return "";
			std::string s = string::f("Jumps lane %d to ", t.lane + 1);
			for (int k = 0; k < t.count; k++)
				s += (k ? ", then " : "") + static_cast<Longhand*>(module)->placeText(t.lane, t.beats[k]);
			return s;
		}
	};

	Longhand() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		for (int i = 0; i < NUM_LANES; i++) {
			std::string lane = string::f("Lane %d ", i + 1);
			lanes[i].points.assign(MAX_POINTS, 0.f);
			configButton(SELECT_PARAM + i, string::f("Select lane %d", i + 1));
			configParam<SpeedQuantity>(SPEED_PARAM + i, -MAX_SPEED_OCTAVES, MAX_SPEED_OCTAVES, 0.f, lane + "speed");
			configButton(SYNC_PARAM + i, lane + "sync to the clock");
			configButton(DIR_PARAM + i, lane + "direction");
			configParam<LengthQuantity>(LENGTH_PARAM + i, 0.f, 8.f, 4.f, lane + "length");
			configButton(POLARITY_PARAM + i, lane + "bipolar or unipolar");
			configSwitch(RANGE_PARAM + i, 0.f, NUM_RANGES - 1, 2.f, lane + "range", {"1 V", "2 V", "5 V", "10 V"});
			configParam(DEPTH_PARAM + i, 0.f, 1.f, 1.f, lane + "depth", "%", 0.f, 100.f)->smoothEnabled = true;
			configInput(AMP_INPUT + i, lane + "amplitude CV (-10 V none, 0 V as set by DEPTH, +10 V full range)");
			configInput(LANE_RESET_INPUT + i, lane + "reset trigger");
			configOutput(LANE_OUTPUT + i, string::f("Lane %d", i + 1));
		}
		marks.assign(MAX_POINTS, 0);
		spare.assign(MAX_POINTS, 0.f);
		for (int n = 0; n < MAX_TRIGGERS; n++)
			configInput<TriggerInfo>(TRIGGER_INPUT + n);
		configParam(BPM_PARAM, 30.f, 300.f, 120.f, "Tempo without a clock", " BPM")->randomizeEnabled = false;
		configButton(PLAY_PARAM, "Play or pause (Space)");
		configButton(STOP_PARAM, "Stop (S). Press again to go back to the start");
		configButton(REC_PARAM, "Record the selected lane (R)");
		configParam(RECORD_KNOB_PARAM, 0.f, 1.f, 0.5f, "Record knob", "%", 0.f, 100.f)->randomizeEnabled = false;
		configButton(COUNT_IN_PARAM, "Count-in before recording");
		configParam(OLD_REC_LENGTH_PARAM, 0.f, 64.f, 4.f, "Unused")->randomizeEnabled = false;
		configParam(OLD_REC_UNIT_PARAM, 0.f, 1.f, 0.f, "Unused")->randomizeEnabled = false;
		configSwitch(REC_MODE_PARAM, MODE_ONCE, MODE_OPEN, MODE_ONCE, "Record mode",
			{"Once round the lane", "Loop: round and round until REC", "Open: past the end, the lane gets longer"})->randomizeEnabled = false;
		configParam(ZOOM_TIME_PARAM, 0.f, 1.f, 0.f, "Zoom in on time", "x", 1024.f)->randomizeEnabled = false;
		configParam(ZOOM_VOLTS_PARAM, 0.f, 1.f, 0.f, "Zoom in on voltage", "x", 32.f)->randomizeEnabled = false;
		configParam(SCROLL_PARAM, 0.f, 1.f, 0.f, "Scroll through time", "%", 0.f, 100.f)->randomizeEnabled = false;
		configButton(VIEW_PARAM, "Show four lanes or one");
		configInput(CLOCK_INPUT, "Clock");
		configInput(RESET_INPUT, "Reset (all lanes)");
		configOutput(CLICK_OUTPUT, "Count-in click");
		buttonDivider.setDivision(32);
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		for (Lane& lane : lanes) {
			lane.sync = true;
			lane.bipolar = false;
			lane.direction = FORWARD;
			lane.exactBeats = 0.0;
			lane.syncWarning = 0.f;
			lane.clear();
		}
		triggers = Triggers();
		selected = 0;
		expanded = false;
		running = true;
		stopped = false;
		countIn = false;
		countInBars = 1;
		recSnap = markerSnap = 0.f;
		viewCenter = 0.5f;
		pulsesPerBeat = 1;
		recState = REC_OFF;
		recFromZero = false;
		restartAll();
	}

	// ---- Settings as text and numbers -----------------------------------------------------------

	/** Speed as a power of 2. Synced lanes move in whole steps: /16, /8 ... x8, x16. */
	/** The speed set by the knob. */
	float knobOctaves(int i) {
		float x = params[SPEED_PARAM + i].getValue();
		return lanes[i].sync ? std::round(x) : x;
	}

	/** SPEED clicks from one speed to the next, but only when synced. */
	float speedDetent(int i, float x) {
		return lanes[i].sync ? std::round(x) : x;
	}

	/** The speed the lane is playing at. */
	float speedOctaves(int i) {
		return lanes[i].octaves;
	}

	/** Takes up a new speed without moving the cursor. A synced lane waits for the next beat, so that it
	stays in time with the clock. before is the master beat one sample ago. */
	void followSpeedKnob(int i, double before) {
		Lane& lane = lanes[i];
		float octaves = knobOctaves(i);
		if (octaves == lane.octaves)
			return;
		if (lane.sync) {
			double beat = std::ceil(before - 1e-9);
			if (beat > master + 1e-9)
				return;
			lane.origin = beat - (beat - lane.origin) * std::exp2((double) lane.octaves - octaves);
		}
		lane.octaves = octaves;
	}

	std::string speedText(int i) {
		float octaves = knobOctaves(i);
		if (lanes[i].sync)
			return octaves < 0.f ? string::f("/%d", 1 << (int) -octaves) : string::f("x%d", 1 << (int) octaves);
		return string::f("x%.2f", std::pow(2.f, octaves));
	}

	bool recordingOpen(int i) {
		return recState == REC_ON && recLane == i && recGrow;
	}

	/** Whether LENGTH is all the way down, which only means something with SYNC off. */
	bool noLength(int i) {
		return !lanes[i].sync && params[LENGTH_PARAM + i].getValue() <= NO_LENGTH_KNOB;
	}

	/** Whether there is nothing to play, and no length set for drawing either. */
	bool isEmpty(int i) {
		return noLength(i) && lanes[i].content <= 0.0;
	}

	/** The longest a lane can be, in beats, or units with SYNC off. */
	double maxBeats(int i) {
		return lanes[i].sync ? MAX_BEATS : MAX_UNITS;
	}

	std::string lengthText(int i) {
		if (lanes[i].sync)
			return beatsText(lengthOf(i));
		return isEmpty(i) ? "no length" : timeText(lengthOf(i));
	}

	float lengthDetentOf(int i, float x) {
		return lanes[i].sync ? lengthDetent(x) : x;
	}

	double lengthOf(int i) {
		// All the way down, it plays all there is. An empty lane still needs some length to be worked out with.
		if (noLength(i) || (recFromZero && recState == REC_ON && recLane == i))
			return std::max(lanes[i].content, 1.0 / POINTS_PER_BEAT);
		float knob = params[LENGTH_PARAM + i].getValue();
		if (lanes[i].exactBeats > 0.0 && knob == lanes[i].exactKnob)
			return lanes[i].exactBeats;
		return lanes[i].sync ? knobToBeats(knob) : knobToUnits(knob);
	}

	void setLength(int i, double beats) {
		beats = clampBeats(beats, 1.0 / 16, maxBeats(i));
		float knob = lanes[i].sync ? clamp((float) std::log2(beats), 0.f, 8.f) : unitsToKnob(beats);
		params[LENGTH_PARAM + i].setValue(knob);
		lanes[i].exactBeats = beats;
		lanes[i].exactKnob = knob;
	}

	float rangeVolts(int i) {
		return RANGES[clamp((int) std::round(params[RANGE_PARAM + i].getValue()), 0, NUM_RANGES - 1)];
	}

	/** Picks the smallest range that volts fit in. */
	void setRange(int i, float volts) {
		int k = 0;
		while (k < NUM_RANGES - 1 && RANGES[k] < volts - 1e-3f)
			k++;
		params[RANGE_PARAM + i].setValue(k);
	}

	float minVolts(int i) {
		return lanes[i].bipolar ? -rangeVolts(i) : 0.f;
	}

	float maxVolts(int i) {
		return rangeVolts(i);
	}

	/** Volts for a distance from zero. */
	float excursionToVolts(int i, float x) {
		return x * rangeVolts(i);
	}

	/** How far volts are from zero, as a fraction of the lane's range: -1..1 when bipolar, 0..1 when
	unipolar. Anything outside the range is cut off. */
	float voltsToExcursion(int i, float volts) {
		return clamp(volts / rangeVolts(i), lanes[i].bipolar ? -1.f : 0.f, 1.f);
	}

	/** Heights are places on the screen, 0 (bottom) to 1 (top). */
	float heightToVolts(int i, float height) {
		return excursionToVolts(i, lanes[i].bipolar ? 2.f * height - 1.f : height);
	}

	float voltsToHeight(int i, float volts, float gain = 1.f) {
		float x = clamp(voltsToExcursion(i, volts) * gain, -1.f, 1.f);
		return lanes[i].bipolar ? 0.5f + 0.5f * x : x;
	}

	/** Switches between bipolar and unipolar. The drawn voltages stay the same, but a unipolar lane
	cuts off the ones below 0 V. */
	void setBipolar(int i, bool bipolar) {
		Lane& lane = lanes[i];
		if (lane.bipolar == bipolar)
			return;
		lane.bipolar = bipolar;
		lane.remeasure();
	}

	// ---- SYNC -----------------------------------------------------------------------------------

	/** How long a beat is now, from CLOCK or the BPM knob. */
	double secondsPerBeat() {
		return wasClocked ? (double) pulsePeriod * pulsesPerBeat : 60.0 / params[BPM_PARAM].getValue();
	}

	void scaleTriggers(Triggers& all, int i, double ratio) {
		for (Trigger& t : all)
			for (int k = 0; t.lane == i && k < t.count; k++)
				t.beats[k] = clampBeats(t.beats[k] * ratio, 0.0, maxBeats(i));
	}

	/** Takes a lane's beats as time, so that it goes on playing the same. An empty lane is left without a
	length. octaves is the speed it is playing at. Returns how many units each beat became. */
	double freeLane(int i, double beatSeconds, float octaves) {
		Lane& lane = lanes[i];
		double length = lengthOf(i), travelled = travelledBeats(i);
		double ratio = beatSeconds / SECONDS_PER_UNIT;
		bool blank = std::all_of(lane.points.begin(), lane.points.end(), [](float v) { return v == 0.f; });
		lane.exactBeats = 0.0;
		if (blank) {
			lane.sync = false;
			lane.content = 0.0;
			lane.travelled = 0.0;
			params[LENGTH_PARAM + i].setValue(0.f);
		}
		else {
			// Too long for the time there is: store it faster, and play it slower.
			while (length * ratio > MAX_UNITS && octaves >= 1.f - MAX_SPEED_OCTAVES) {
				ratio /= 2.0;
				octaves -= 1.f;
			}
			int count = (int) std::ceil(length * ratio * POINTS_PER_BEAT - 1e-6);
			for (int k = 0; k < MAX_POINTS; k++) {
				double beats = k / ratio / POINTS_PER_BEAT;
				double x = beats * POINTS_PER_BEAT;
				int a = (int) (x + 1e-9);
				if (k < count)
					spare[k] = voltsAt(i, std::min(beats, length), length);
				else
					spare[k] = a + 1 < MAX_POINTS ? crossfade(lane.points[a], lane.points[a + 1], clamp((float) (x - a), 0.f, 1.f)) : 0.f;
			}
			std::copy(spare.begin(), spare.end(), lane.points.begin());
			lane.sync = false;
			setLength(i, length * ratio);
			lane.content = lengthOf(i);
			lane.travelled = travelled * ratio;
		}
		params[SPEED_PARAM + i].setValue(octaves);
		lane.octaves = knobOctaves(i);
		lane.length = lengthOf(i);
		lane.origin = 0.0;
		lane.remeasure();
		scaleTriggers(triggers, i, ratio);
		return ratio;
	}

	/** Beats and time have too little in common to keep what was recorded, so this clears it. */
	void syncLane(int i) {
		Lane& lane = lanes[i];
		double ratio = SECONDS_PER_UNIT / secondsPerBeat();
		lane.clear();
		lane.sync = true;
		lane.exactBeats = 0.0;
		params[LENGTH_PARAM + i].setValue(paramQuantities[LENGTH_PARAM + i]->defaultValue);
		lane.octaves = knobOctaves(i);
		lane.length = lengthOf(i);
		// In line with beat 1.
		lane.origin = 0.0;
		lane.travelled = 0.0;
		scaleTriggers(triggers, i, ratio);
	}

	/** SYNC was pressed. When that would clear something, it takes a second press. */
	void pressSync(int i) {
		Lane& lane = lanes[i];
		if (!lane.sync && lane.content > 0.0 && lane.syncWarning <= 0.f) {
			lane.syncWarning = SYNC_WARNING_SECONDS;
			return;
		}
		lane.syncWarning = 0.f;
		if (recState == REC_COUNT_IN && recLane == i)
			cancelCountIn();
		if (holdLane == i)
			holdFrom = holdUntil = 0.0;
		if (!takeStarted) {
			saveTake(i, beforeTake);
			takeIsSync = true;
			takeStarted = true;
		}
		if (lane.sync)
			freeLane(i, secondsPerBeat(), knobOctaves(i));
		else
			syncLane(i);
	}

	// ---- Position in time -----------------------------------------------------------------------

	double travelledBeats(int i) {
		if (lanes[i].sync)
			return (master - lanes[i].origin) * std::exp2((double) speedOctaves(i));
		return lanes[i].travelled;
	}

	/** Where in the lane a distance travelled lands, for the lane's direction. */
	static double foldPosition(double travelled, double length, int direction) {
		double span = direction == BACK_AND_FORTH ? 2.0 * length : length;
		double p = travelled - span * std::floor(travelled / span);
		if (direction == BACKWARD)
			return length - p;
		if (direction == BACK_AND_FORTH && p > length)
			return span - p;
		return p;
	}

	/** Takes up a new length without moving the cursor, if the cursor still fits in it. Otherwise it wraps
	round. Lengths are whole beats when synced, so the lane stays on the beat. */
	void followLength(int i, double length) {
		Lane& lane = lanes[i];
		double old = lane.length;
		if (length == old)
			return;
		lane.length = length;
		if (recState == REC_ON && recLane == i && recBeats > 0.0) {
			// Still once round, at the new length.
			recBeats *= length / old;
			recPointsLeft = std::max((int64_t) std::ceil((recBeats - recPos) * POINTS_PER_BEAT - 1e-6), (int64_t) 0);
		}
		double travelled = travelledBeats(i);
		// A lane waiting at its start stays there, which is the end of the drawing when backward.
		if (old <= 0.0 || travelled == 0.0)
			return;
		double p = foldPosition(travelled, old, lane.direction);
		if (p > length)
			p = std::fmod(p, length);
		double distance = p;
		if (lane.direction == BACKWARD)
			distance = length - p;
		else if (lane.direction == BACK_AND_FORTH && foldPosition(travelled, 2.0 * old, FORWARD) > old)
			distance = 2.0 * length - p;
		lane.travelled = distance;
		lane.origin = master - distance / std::exp2((double) speedOctaves(i));
	}

	float voltsAt(int i, double beats, double length) {
		const Lane& lane = lanes[i];
		double x = beats * POINTS_PER_BEAT;
		int count = clamp((int) std::ceil(length * POINTS_PER_BEAT - 1e-6), 1, MAX_POINTS);
		int a = clamp((int) x, 0, count - 1);
		// The last point leads back to the first, except when bouncing off the end.
		int b = a + 1 < count ? a + 1 : (lane.direction == BACK_AND_FORTH ? a : 0);
		return crossfade(lane.points[a], lane.points[b], clamp((float) (x - a), 0.f, 1.f));
	}

	void restartLane(int i) {
		// Its triggers start again from their parent markers too.
		for (int n = 0; n < MAX_TRIGGERS; n++)
			if (triggers[n].lane == i)
				nextMarker[n] = 0;
		lanes[i].origin = master;
		lanes[i].travelled = 0.0;
		lanes[i].octaves = knobOctaves(i);
		lanes[i].length = lengthOf(i);
	}

	/** Plays a lane from a place in its drawing, in its current direction. A synced lane keeps the clock's tempo but is no longer
	lined up with beat 1, until the next reset. */
	void seek(int i, double beats) {
		if (recState == REC_ON && recLane == i)
			return;
		// Playback will start on the next pulse, which moves the master beat on to it. Move it now, so
		// the lane still starts where it was clicked.
		if (lanes[i].sync && wasClocked && (!running || awaitPulse))
			master = std::ceil(master * pulsesPerBeat - 1e-9) / pulsesPerBeat;
		// A speed waiting for the next beat starts here instead.
		lanes[i].octaves = knobOctaves(i);
		lanes[i].length = lengthOf(i);
		double distance = lanes[i].direction == BACKWARD ? lengthOf(i) - beats : beats;
		lanes[i].travelled = distance;
		lanes[i].origin = master - distance / std::exp2((double) speedOctaves(i));
	}

	// ---- Trigger inputs -------------------------------------------------------------------------

	/** The free spot nearest to where a jack wants to be, or -1 if the gaps are all too small. */
	float freeJackSpot(float wanted) {
		const float lo = JACK_GAP / 2.f, hi = 1.f - JACK_GAP / 2.f;
		std::vector<float> candidates = {clamp(wanted, lo, hi)};
		for (const Trigger& t : triggers) {
			if (t.active) {
				candidates.push_back(t.jack - JACK_GAP);
				candidates.push_back(t.jack + JACK_GAP);
			}
		}
		float best = -1.f;
		for (float x : candidates) {
			bool fits = x >= lo - 1e-5f && x <= hi + 1e-5f;
			for (const Trigger& t : triggers)
				fits = fits && !(t.active && std::fabs(t.jack - x) < JACK_GAP - 1e-5f);
			if (fits && (best < 0.f || std::fabs(x - wanted) < std::fabs(best - wanted)))
				best = x;
		}
		return best;
	}

	/** Moves a place in a lane to the nearest line of the markers' grid. */
	double snapMarker(int lane, double beats) {
		// The grid is made of beats.
		if (markerSnap <= 0.f || !lanes[lane].sync)
			return beats;
		double k = std::round(beats / markerSnap);
		// The end of the lane is its start again, so stay before it.
		double last = std::ceil(lengthOf(lane) / markerSnap - 1e-9) - 1.0;
		return clampBeats(k, 0.0, last) * markerSnap;
	}

	/** Adds a trigger input and returns its number, or -1 if they are all in use. */
	int addTrigger(int lane, double beats) {
		int slot = -1;
		for (int n = MAX_TRIGGERS - 1; n >= 0; n--)
			if (!triggers[n].active && !inputs[TRIGGER_INPUT + n].isConnected())
				slot = n;
		if (slot < 0)
			return -1;
		Trigger t;
		t.active = true;
		t.lane = lane;
		nextMarker[slot] = 0;
		t.beats[0] = beats;
		float wanted = beats / lengthOf(lane);
		t.jack = freeJackSpot(wanted);
		if (t.jack < 0.f) {
			// Enough room, but in pieces: space all the jacks out evenly, in the same order.
			t.jack = wanted;
			triggers[slot] = t;
			std::vector<Trigger*> order;
			for (Trigger& other : triggers)
				if (other.active)
					order.push_back(&other);
			std::sort(order.begin(), order.end(), [](Trigger* a, Trigger* b) { return a->jack < b->jack; });
			for (size_t k = 0; k < order.size(); k++)
				order[k]->jack = (k + 0.5f) / order.size();
			return slot;
		}
		triggers[slot] = t;
		return slot;
	}

	/** Adds a child marker after a trigger's others. Returns whether there was room for it. */
	bool addMarker(int n, double beats) {
		Trigger& t = triggers[n];
		if (!t.active || t.count >= MAX_MARKERS)
			return false;
		// If the last marker was just played, the new one is next.
		t.beats[t.count] = beats;
		t.count++;
		return true;
	}

	/** Removes one marker of several. If it was the parent, the next one takes over. */
	void removeMarker(int n, int k) {
		Trigger& t = triggers[n];
		if (t.count < 2 || k < 0 || k >= t.count)
			return;
		for (int j = k; j < t.count - 1; j++)
			t.beats[j] = t.beats[j + 1];
		t.count--;
		if (nextMarker[n] > k)
			nextMarker[n]--;
	}

	void processTriggers() {
		for (int n = 0; n < MAX_TRIGGERS; n++) {
			bool fired = triggerIn[n].process(inputs[TRIGGER_INPUT + n].getVoltage(), 0.1f, 1.f);
			const Trigger& t = triggers[n];
			if (!fired || !running || !t.active || (recState == REC_ON && recLane == t.lane))
				continue;
			// Markers past the end of a shortened lane are skipped until the lane reaches them again.
			for (int tries = 0; tries < t.count; tries++) {
				int k = nextMarker[n] < t.count ? nextMarker[n] : 0;
				nextMarker[n] = k + 1;
				if (t.beats[k] < lengthOf(t.lane)) {
					seek(t.lane, t.beats[k]);
					break;
				}
			}
		}
	}

	void restartAll() {
		master = 0.0;
		pulse = 0;
		// With a clock, hold beat 1 until its pulse arrives, unless it only just did.
		awaitPulse = wasClocked && !(pulseSeen && sincePulse < RESET_GRACE_SECONDS);
		for (int i = 0; i < NUM_LANES; i++)
			restartLane(i);
		recStart = holdFrom = holdUntil = countFrom = 0.0;
		if (recState == REC_COUNT_IN)
			recStart = holdUntil = counting ? countBeats : 0.0;
		else if (recState == REC_ON)
			startPass(0.0);
		lastClickBeat = -1;
	}

	void holdForPulse() {
		if (!wasClocked)
			return;
		pulse = (int64_t) std::ceil(master * pulsesPerBeat - 1e-9);
		awaitPulse = true;
	}

	void setPulsesPerBeat(int n) {
		pulsePeriod *= (float) pulsesPerBeat / n;
		pulsesPerBeat = n;
		pulseSeen = false;
		oddGap = false;
		holdForPulse();
	}

	void advanceMaster(float dt, bool clocked) {
		// Checked even when unpatched, so a clock patched in mid-pulse counts from that pulse.
		bool clockPulse = clockTrigger.process(inputs[CLOCK_INPUT].getVoltage(), 0.1f, 1.f);
		if (clocked != wasClocked) {
			wasClocked = clocked;
			awaitPulse = false;
			pulseSeen = false;
			oddGap = false;
			pulsePeriod = 60.f / params[BPM_PARAM].getValue() / pulsesPerBeat;
			holdForPulse();
		}
		if (!clocked) {
			if (running)
				master += dt * params[BPM_PARAM].getValue() / 60.0;
			return;
		}

		sincePulse += dt;
		if (clockPulse) {
			if (pulseSeen) {
				// One long gap is a clock that stopped and restarted; two in a row is a slower tempo.
				bool odd = sincePulse > 2.5f * pulsePeriod;
				if (!odd || oddGap)
					pulsePeriod = sincePulse;
				oddGap = odd && !oddGap;
			}
			pulseSeen = true;
			sincePulse = 0.f;
			if (running) {
				if (awaitPulse)
					awaitPulse = false;
				else
					pulse++;
				master = std::max(master, (double) pulse / pulsesPerBeat);
			}
		}
		else if (running && !awaitPulse) {
			// Glide towards the next pulse and wait there if it is late.
			double next = (double) (pulse + 1) / pulsesPerBeat;
			master = std::min(master + dt / (pulsePeriod * pulsesPerBeat), std::max(master, next));
		}
	}

	// ---- Recording ------------------------------------------------------------------------------

	bool held(int i) {
		if (holdLane != i)
			return false;
		// A lane that isn't synced mustn't set off before the pulse that recording starts on.
		if (recState == REC_COUNT_IN && awaitPulse)
			return true;
		return master >= holdFrom - 1e-9 && master < holdUntil - 1e-9;
	}

	/** Keeps a paused synced lane where it is while the master beat moves on. */
	void holdCursor(double before) {
		double from = std::max(before, holdFrom), until = std::min(master, holdUntil);
		if (until > from && lanes[holdLane].sync)
			lanes[holdLane].origin += until - from;
	}

	/** Lets a paused cursor go when there will be no recording. A synced lane waits for the beat. */
	void cancelCountIn() {
		recState = REC_OFF;
		holdUntil = lanes[holdLane].sync ? std::min(holdUntil, std::ceil(master - 1e-9)) : 0.0;
	}

	void pressRecord() {
		if (recState == REC_COUNT_IN) {
			cancelCountIn();
			return;
		}
		if (recState == REC_ON) {
			finishRecording();
			return;
		}
		recLane = selected;
		bool playing = running && !awaitPulse;
		if (!running) {
			running = true;
			holdForPulse();
		}
		Lane& lane = lanes[recLane];
		if (!lane.sync) {
			// There are no beats to count in or to wait for.
			counting = false;
			recStart = countFrom = master;
			holdFrom = holdUntil = 0.0;
			followLength(recLane, lengthOf(recLane));
			beginRecording();
			return;
		}
		double now = awaitPulse ? (double) pulse / pulsesPerBeat : master;
		counting = countIn;
		countBeats = countInBars * BEATS_PER_BAR;
		holdLane = recLane;
		// The cursor waits through the count, which is whole bars, so that it is still in time afterwards.
		if (counting && recSnap > 0.f) {
			// It plays on to the next line of the grid, and the count starts there.
			countFrom = nextSnap(now, recSnap);
			recStart = countFrom + countBeats;
			holdFrom = countFrom;
		}
		else if (counting) {
			// The count starts at once, from the nearest beat. From a standstill, that is wherever it stands.
			double beat = playing ? std::round(now) : now;
			countFrom = master;
			recStart = beat + countBeats;
			if (playing && lane.sync && beat < master)
				lane.origin += master - beat;
			holdFrom = playing && lane.sync ? std::max(beat, master) : master;
		}
		else {
			recStart = nextSnap(now, recSnap);
			holdFrom = recSnap > 0.f ? recStart : master;
		}
		holdUntil = recStart;
		// Joining the count partway through a beat, leave out that beat's click. It would be off the beat.
		lastClickBeat = -1;
		double left = std::ceil(recStart - master - 1e-9);
		if (counting && !awaitPulse && left - (recStart - master) > 0.1)
			lastClickBeat = countBeats - (int64_t) left;
		recState = REC_COUNT_IN;
	}

	/** Copies a lane's picture and length. This runs as a recording starts, so it must not allocate. */
	void saveTake(int i, Take& take) {
		const Lane& lane = lanes[i];
		take.lane = i;
		take.sync = lane.sync;
		take.content = lane.content;
		take.speedKnob = params[SPEED_PARAM + i].getValue();
		take.triggers = triggers;
		std::copy(lane.points.begin(), lane.points.end(), take.points.begin());
		take.lengthKnob = params[LENGTH_PARAM + i].getValue();
		take.exactBeats = lane.exactBeats;
		take.exactKnob = lane.exactKnob;
	}

	void restoreTake(const Take& take) {
		// Undoing a recording that is still going calls it off.
		if (recState == REC_ON && recLane == take.lane)
			cancelRecording();
		Lane& lane = lanes[take.lane];
		bool switched = lane.sync != take.sync;
		lane.sync = take.sync;
		lane.content = take.content;
		lane.syncWarning = 0.f;
		std::copy(take.points.begin(), take.points.end(), lane.points.begin());
		params[LENGTH_PARAM + take.lane].setValue(take.lengthKnob);
		lane.exactBeats = take.exactBeats;
		lane.exactKnob = take.exactKnob;
		lane.remeasure();
		if (switched) {
			params[SPEED_PARAM + take.lane].setValue(take.speedKnob);
			triggers = take.triggers;
			restartLane(take.lane);
		}
	}

	/** Stops recording without finishing it off. */
	void cancelRecording() {
		recState = REC_OFF;
		if (recFromZero)
			lanes[recLane].direction = recDirection;
		recFromZero = false;
	}

	enum StandardShape { SINE, TRIANGLE, SQUARE, UP_RAMP, DOWN_RAMP, NUM_STANDARD_SHAPES };

	/** Height of a standard shape at point k of a cycle of n points, 0 to 1. */
	static float standardHeight(int shape, int k, int n) {
		float p = (float) k / n;
		switch (shape) {
			case SINE: return 0.5f + 0.5f * std::sin(2.f * float(M_PI) * p);
			case TRIANGLE: return p < 0.25f ? 0.5f + 2.f * p : p < 0.75f ? 1.5f - 2.f * p : 2.f * p - 1.5f;
			case SQUARE: return p < 0.5f ? 1.f : 0.f;
			// The last point is the far end of the ramp, so that it covers the whole range.
			case UP_RAMP: return (float) k / (n - 1);
			default: return 1.f - (float) k / (n - 1);
		}
	}

	/** Replaces a lane's drawing with a standard shape that fills its range, one cycle every so many
	beats. It repeats to fill the lane, which grows if the cycles don't fit evenly. */
	void drawStandardShape(int i, int shape, double cycleBeats) {
		Lane& lane = lanes[i];
		double old = noLength(i) ? cycleBeats : lengthOf(i);
		// A synced lane has to be whole beats long to stay on the beat.
		double beats = lane.sync ? std::ceil(old - 1e-6) : old;
		beats = std::min(std::ceil(beats / cycleBeats - 1e-6) * cycleBeats, maxBeats(i));
		if (noLength(i) || std::fabs(beats - old) > 1e-9)
			setLength(i, beats);
		lane.content = lane.sync ? 0.0 : beats;
		params[SPEED_PARAM + i].setValue(0.f);
		int n = (int) std::round(cycleBeats * POINTS_PER_BEAT);
		int count = clamp((int) std::round(beats * POINTS_PER_BEAT), 1, MAX_POINTS);
		for (int k = 0; k < MAX_POINTS; k++)
			lane.points[k] = k < count ? heightToVolts(i, standardHeight(shape, k % n, n)) : 0.f;
		lane.remeasure();
	}

	/** Sets out to record under the cursor, starting after d beats travelled. */
	void startPass(double d) {
		const Lane& lane = lanes[recLane];
		bool open = recFromZero || recMode() == MODE_OPEN;
		recBeats = open ? 0.0 : lane.length;
		if (!open && lane.direction == BACK_AND_FORTH) {
			// From partway along: to the end it is heading for, then the whole way back.
			double toEnd = lane.length - std::fmod(foldPosition(d, 2.0 * lane.length, FORWARD), lane.length);
			if (toEnd > 1e-6 && toEnd < lane.length - 1e-6)
				recBeats += toEnd;
		}
		recPos = 0.0;
		recPointsLeft = (int64_t) std::ceil(recBeats * POINTS_PER_BEAT - 1e-6);
		recDistance = d;
		recFirst = true;
		recIndex = -1;
		recReturning = lane.direction == BACK_AND_FORTH && d > lane.length + 1e-6;
	}

	void beginRecording() {
		if (!takeStarted) {
			saveTake(recLane, beforeTake);
			takeIsSync = false;
			takeStarted = true;
		}
		Lane& lane = lanes[recLane];
		lane.syncWarning = 0.f;
		recFromZero = noLength(recLane);
		if (recFromZero) {
			// From the same place, but forward. Waiting at its start, a backward lane is at the end of its drawing.
			double p = lane.content > 0.0 && lane.travelled != 0.0 ? foldPosition(lane.travelled, lane.length, lane.direction) : 0.0;
			recDirection = lane.direction;
			lane.direction = FORWARD;
			lane.travelled = p;
		}
		double speed = std::exp2((double) speedOctaves(recLane));
		recDistance = lane.sync ? (recStart - lane.origin) * speed : lane.travelled;
		recValue = recLast = params[RECORD_KNOB_PARAM].getValue();
		markNow++;
		markStart = -1;
		recGrow = recFromZero || (recMode() == MODE_OPEN && lane.direction != BACKWARD);
		recBase = recFromZero ? lane.content : lane.length;
		recEnd = 0.0;
		recTop = -1;
		if (recGrow) {
			// Count from the lane's start, leaving out the times it has gone round.
			double span = lane.direction == BACK_AND_FORTH ? 2.0 * lane.length : lane.length;
			moveBack(std::min(span * std::floor((recDistance + 1e-6) / span), recDistance));
		}
		startPass(recDistance);
		recState = REC_ON;
	}

	/** Takes whole trips off the distance the recording lane has travelled. */
	void moveBack(double beats) {
		Lane& lane = lanes[recLane];
		lane.travelled -= beats;
		lane.origin += beats / std::exp2((double) speedOctaves(recLane));
		recDistance -= beats;
	}

	/** Open recording: makes the lane longer as the cursor reaches its end. */
	void growLane() {
		int i = recLane;
		Lane& lane = lanes[i];
		if (lengthOf(i) != lane.length) {
			// The LENGTH knob was turned. Grow from there instead.
			followLength(i, lengthOf(i));
			recBase = lane.length;
			recEnd = 0.0;
			recTop = -1;
			recReturning = lane.direction == BACK_AND_FORTH && travelledBeats(i) > lane.length;
			return;
		}
		double beats = travelledBeats(i);
		if (recReturning) {
			if (beats < 2.0 * lane.length)
				return;
			moveBack(2.0 * lane.length);
			beats -= 2.0 * lane.length;
			recReturning = false;
		}
		if (beats > recBase)
			recEnd = std::max(recEnd, std::min(beats, maxBeats(i)));
		if (beats < lane.length - 1e-9)
			return;
		if (beats >= maxBeats(i) - 1e-9) {
			recEnd = maxBeats(i);
			finishRecording();
			return;
		}
		double longer = std::min(std::floor(beats + 1e-6) + 1.0, maxBeats(i));
		if (recFromZero)
			lane.content = longer;
		else
			setLength(i, longer);
		lane.length = lengthOf(i);
	}

	/** Records under the cursor as it travels. step is how far it has just moved. */
	void punchIn(double step) {
		Lane& lane = lanes[recLane];
		double travelled = travelledBeats(recLane);
		if (std::fabs(recDistance - (travelled - step)) > 1e-6) {
			// A reset, or a new length, moved the cursor.
			recDistance = travelled - step;
			recFirst = true;
			recIndex = -1;
		}
		int64_t from = (int64_t) std::floor(recDistance * POINTS_PER_BEAT + 1e-6);
		if (recFirst)
			from = (int64_t) std::ceil(recDistance * POINTS_PER_BEAT - 1e-6) - 1;
		int64_t to = (int64_t) std::floor(travelled * POINTS_PER_BEAT + 1e-6);
		int count = clamp((int) std::ceil(lane.length * POINTS_PER_BEAT - 1e-6), 1, MAX_POINTS);
		bool endless = recMode() != MODE_ONCE || recBeats == 0.0;
		for (int64_t n = from + 1; n <= to && (endless || recPointsLeft > 0); n++) {
			double p = foldPosition((double) n / POINTS_PER_BEAT, lane.length, lane.direction);
			int k = std::max((int) std::floor(p * POINTS_PER_BEAT + 1e-6), 0);
			if (k >= count)
				k = lane.direction == BACK_AND_FORTH ? count - 1 : 0;
			float volts = heightToVolts(recLane, crossfade(recLast, recValue, float(n - from) / (to - from)));
			lane.points[k] = volts;
			marks[k] = markNow;
			if (markStart < 0)
				markStart = k;
			// Going round the end, a length that isn't a whole number of points could miss one.
			if (recIndex >= 0 && std::abs(k - recIndex) > 1) {
				lane.points[0] = lane.points[count - 1] = volts;
				marks[0] = marks[count - 1] = markNow;
			}
			recIndex = k;
			if (recGrow && k >= recBase * POINTS_PER_BEAT)
				recTop = std::max(recTop, k);
			recPointsLeft--;
			recFirst = false;
		}
		if (to > from)
			recLast = recValue;
		recDistance = travelled;
		recPos += step;
		if (!endless && recPos >= recBeats - 1e-9)
			finishRecording();
	}

	void finishRecording() {
		Lane& lane = lanes[recLane];
		recState = REC_OFF;
		// The lane was playing all along, so it just carries on.
		if (recGrow) {
			// It never gets shorter. A synced lane is whole beats long, to stay on the beat.
			double end = std::max(recBase, lane.sync ? std::round(recEnd) : recEnd);
			if (recFromZero)
				end = std::max(end, MIN_FREE_SECONDS / SECONDS_PER_UNIT);
			int count = std::min((int) std::ceil(end * POINTS_PER_BEAT - 1e-6), MAX_POINTS);
			// Rounding up to the beat leaves a gap: hold the last value.
			if (recTop >= 0)
				for (int k = recTop + 1; k < count; k++)
					lane.points[k] = lane.points[recTop];
			if (recFromZero || lengthOf(recLane) != end)
				setLength(recLane, end);
			lane.length = lengthOf(recLane);
			if (recFromZero) {
				// Play on from here, in the direction it was set to.
				double p = std::min(lane.travelled, lane.length);
				lane.direction = recDirection;
				lane.travelled = lane.direction == BACKWARD ? lane.length - p : p;
				lane.content = lane.length;
				recFromZero = false;
			}
		}
		if (!lane.sync)
			lane.content = std::max(lane.content, lane.length);
		lane.remeasure();
	}

	void processRecording(float dt) {
		if (recState == REC_COUNT_IN && running && !awaitPulse && master >= recStart - 1e-9) {
			beginRecording();
		}
		if (recState != REC_ON)
			return;
		// Knob moves arrive in steps from the screen; round them off a little.
		recValue += (params[RECORD_KNOB_PARAM].getValue() - recValue) * std::min(1.f, dt / 0.008f);
	}

	/** Whether it can't start until a clock that isn't running does. */
	bool waitingForClock() {
		return awaitPulse && !(pulseSeen && sincePulse < 2.5f * pulsePeriod);
	}

	/** Whether it is still playing on to the line of the grid where the count starts. */
	bool beforeCount() {
		return counting && master < countFrom - 1e-9;
	}

	/** The count to show before recording starts, 1 to 4 and round again. */
	int countInNumber() {
		int left = clamp((int) std::ceil(countInLeft() - 1e-9), 1, countBeats);
		return (countBeats - left) % BEATS_PER_BAR + 1;
	}

	/** Beats left before recording starts, or 0. */
	double countInLeft() {
		return recState == REC_COUNT_IN ? std::max(0.0, recStart - master) : 0.0;
	}

	float processClick(float dt) {
		if (recState == REC_COUNT_IN && running && !awaitPulse) {
			// Beat number within the count-in, from 0. Before it starts this is negative.
			int64_t beat = countBeats - (int64_t) std::ceil(recStart - master - 1e-9);
			if (counting && beat >= 0 && beat < countBeats && beat != lastClickBeat) {
				lastClickBeat = beat;
				clickTime = 0.f;
				clickAccent = beat % BEATS_PER_BAR == 0;
			}
		}
		if (clickTime >= 0.05f)
			return 0.f;
		float v = 5.f * std::sin(2.f * float(M_PI) * (clickAccent ? 1600.f : 1000.f) * clickTime) * (1.f - clickTime / 0.05f);
		clickTime += dt;
		return v;
	}

	// ---- Buttons --------------------------------------------------------------------------------

	/** Transport keys pressed since the buttons were last read. Set by the panel. */
	enum TransportKey { KEY_NONE = 0, KEY_PLAY = 1, KEY_STOP = 2, KEY_REC = 4 };
	std::atomic<int> keysPressed{0};

	bool pressed(int param) {
		return buttons[param].process(params[param].getValue() > 0.5f);
	}

	/** Pausing also ends a recording, or calls off its count-in. */
	void pause() {
		if (recState == REC_ON)
			finishRecording();
		else if (recState == REC_COUNT_IN)
			cancelCountIn();
		running = false;
	}

	void processButtons() {
		for (int i = 0; i < NUM_LANES; i++) {
			Lane& lane = lanes[i];
			if (pressed(SELECT_PARAM + i))
				selected = i;
			bool recordingThis = recState == REC_ON && recLane == i;
			if (pressed(SYNC_PARAM + i) && !recordingThis)
				pressSync(i);
			if (pressed(DIR_PARAM + i) && !recordingThis) {
				// Turn round on the spot, from wherever the cursor is.
				followLength(i, lengthOf(i));
				double p = foldPosition(travelledBeats(i), lane.length, lane.direction);
				lane.direction = (lane.direction + 1) % NUM_DIRECTIONS;
				seek(i, p);
			}
			if (pressed(POLARITY_PARAM + i) && !recordingThis)
				setBipolar(i, !lane.bipolar);
		}
		int keys = keysPressed.exchange(0);
		if (pressed(PLAY_PARAM) || (keys & KEY_PLAY)) {
			if (running) {
				pause();
				stopped = false;
			}
			else {
				running = true;
				holdForPulse();
			}
		}
		if (pressed(STOP_PARAM) || (keys & KEY_STOP)) {
			if (running)
				pause();
			else
				restartAll();
			stopped = true;
		}
		if (pressed(REC_PARAM) || (keys & KEY_REC))
			pressRecord();
		if (pressed(COUNT_IN_PARAM))
			countIn = !countIn;
		if (pressed(VIEW_PARAM))
			expanded = !expanded;
	}

	// ---- Amplitude ------------------------------------------------------------------------------

	void measurePeak(int i, double length) {
		Lane& lane = lanes[i];
		float lo = minVolts(i), hi = maxVolts(i);
		if (length != lane.scannedBeats || lo != lane.scannedMin || hi != lane.scannedMax) {
			lane.scannedBeats = length;
			lane.scannedMin = lo;
			lane.scannedMax = hi;
			lane.remeasure();
		}
		if (!lane.scanning)
			return;
		int count = clamp((int) std::ceil(length * POINTS_PER_BEAT - 1e-6), 1, MAX_POINTS);
		int end = std::min(lane.scanIndex + 16, count);
		for (int k = lane.scanIndex; k < end; k++)
			lane.scanPeak = std::max(lane.scanPeak, std::fabs(voltsToExcursion(i, lane.points[k])));
		lane.scanIndex = end;
		if (end >= count) {
			lane.peak = lane.scanPeak;
			lane.scanning = false;
		}
	}

	/** DEPTH sets the size of the shape. From there, amplitude CV of -10 V flattens it, 0 V leaves it, and
	+10 V grows it until its peak fills the range. */
	float amplitudeGain(int i) {
		float depth = params[DEPTH_PARAM + i].getValue();
		if (!inputs[AMP_INPUT + i].isConnected())
			return depth;
		float cv = clamp(inputs[AMP_INPUT + i].getVoltage() / 10.f, -1.f, 1.f);
		if (cv <= 0.f)
			return depth * (1.f + cv);
		float peak = lanes[i].peak;
		return peak < 1e-4f ? depth : crossfade(depth, 1.f / peak, cv);
	}

	// ---- Audio ----------------------------------------------------------------------------------

	void process(const ProcessArgs& args) override {
		float dt = args.sampleTime;
		if (buttonDivider.process())
			processButtons();

		if (resetTrigger.process(inputs[RESET_INPUT].getVoltage(), 0.1f, 1.f))
			restartAll();
		int seekTo = seekLane.exchange(-1);
		if (seekTo >= 0)
			seek(seekTo, seekBeats);
		double before = master;
		advanceMaster(dt, inputs[CLOCK_INPUT].isConnected());
		holdCursor(before);
		processRecording(dt);
		processTriggers();
		outputs[CLICK_OUTPUT].setVoltage(processClick(dt));

		for (int i = 0; i < NUM_LANES; i++) {
			Lane& lane = lanes[i];
			bool recordingThis = recState == REC_ON && recLane == i;
			if (laneResetTrigger[i].process(inputs[LANE_RESET_INPUT + i].getVoltage(), 0.1f, 1.f) && !recordingThis)
				restartLane(i);
			followSpeedKnob(i, before);
			lane.syncWarning = std::max(lane.syncWarning - dt, 0.f);
			if (running && !lane.sync && !held(i))
				lane.travelled += dt / SECONDS_PER_UNIT * std::exp2((double) speedOctaves(i));

			if (recordingThis && recGrow && running) {
				growLane();
				recordingThis = recState == REC_ON;
			}
			double length = lengthOf(i);
			followLength(i, length);
			lane.position = foldPosition(travelledBeats(i), length, lane.direction);
			float volts;
			if (recordingThis) {
				double moved = lane.sync ? master - std::max(before, recStart) : dt / SECONDS_PER_UNIT;
				if (running)
					punchIn(moved * std::exp2((double) speedOctaves(i)));
				volts = heightToVolts(i, recValue);
			}
			else {
				volts = voltsAt(i, lane.position, length);
				measurePeak(i, length);
			}
			lane.gain = amplitudeGain(i);
			float x = clamp(voltsToExcursion(i, volts) * lane.gain, -1.f, 1.f);
			bool silent = stopped && !running;
			outputs[LANE_OUTPUT + i].setVoltage(silent ? 0.f : clamp(excursionToVolts(i, x), -MAX_VOLTS, MAX_VOLTS));
		}
	}

	// ---- Saving ---------------------------------------------------------------------------------

	/** One lane's drawing. Voltages are 16-bit, -10 to 10 V, base64-encoded, up to the last one that
	isn't 0 V. */
	json_t* shapeToJson(int i) {
		Lane& lane = lanes[i];
		int count = MAX_POINTS;
		while (count > 0 && lane.points[count - 1] == 0.f)
			count--;
		std::vector<uint8_t> bytes(count * 2);
		for (int k = 0; k < count; k++) {
			// 65534 is even, so 0 V is stored exactly.
			int v = (int) std::round(clamp(lane.points[k] / MAX_VOLTS, -1.f, 1.f) * 32767.f) + 32767;
			bytes[2 * k] = v & 0xff;
			bytes[2 * k + 1] = v >> 8;
		}
		json_t* root = json_object();
		json_object_set_new(root, "bipolar", json_boolean(lane.bipolar));
		json_object_set_new(root, "beats", json_real(lengthOf(i)));
		json_object_set_new(root, "pointsPerBeat", json_integer(POINTS_PER_BEAT));
		if (!lane.sync) {
			// Its beats are units of half a second.
			json_object_set_new(root, "free", json_true());
			json_object_set_new(root, "content", json_real(lane.content));
		}
		json_object_set_new(root, "volts", json_string(string::toBase64(bytes).c_str()));
		return root;
	}

	/** Set while loading a patch from when lanes had MIN and MAX knobs. */
	bool oldPatch = false;
	float oldMin[NUM_LANES] = {}, oldMax[NUM_LANES] = {};

	void fromJson(json_t* root) override {
		json_t* dataJ = json_object_get(root, "data");
		oldPatch = json_object_get(dataJ, "lanes") && !json_object_get(dataJ, "format");
		if (oldPatch) {
			std::fill(oldMin, oldMin + NUM_LANES, -5.f);
			std::fill(oldMax, oldMax + NUM_LANES, 5.f);
			size_t index;
			json_t* paramJ;
			json_array_foreach(json_object_get(root, "params"), index, paramJ) {
				json_t* idJ = json_object_get(paramJ, "id");
				int id = idJ ? json_integer_value(idJ) : index;
				float v = json_number_value(json_object_get(paramJ, "value"));
				if (id >= RANGE_PARAM && id < RANGE_PARAM + NUM_LANES)
					oldMin[id - RANGE_PARAM] = clamp(v, -MAX_VOLTS, MAX_VOLTS);
				else if (id >= DEPTH_PARAM && id < DEPTH_PARAM + NUM_LANES)
					oldMax[id - DEPTH_PARAM] = clamp(v, 0.f, MAX_VOLTS);
			}
		}
		try {
			Module::fromJson(root);
		}
		catch (...) {
			oldPatch = false;
			throw;
		}
		oldPatch = false;
	}

	/** Loads a drawing, its polarity, and its range if it has one, but not its length. Returns false if
	it isn't a drawing. Early versions had MIN and MAX instead of a range, and the earliest saved heights
	between them as "points", not volts. */
	bool shapeFromJson(int i, json_t* root) {
		json_t* pointsJ = json_object_get(root, "volts");
		bool heights = !pointsJ;
		if (heights)
			pointsJ = json_object_get(root, "points");
		json_t* rateJ = json_object_get(root, "pointsPerBeat");
		if (!json_is_string(pointsJ) || !json_is_integer(rateJ) || json_integer_value(rateJ) != POINTS_PER_BEAT)
			return false;
		std::vector<uint8_t> bytes;
		try {
			bytes = string::fromBase64(json_string_value(pointsJ));
		}
		catch (std::exception& e) {
			return false;
		}
		Lane& lane = lanes[i];
		json_t* bipolarJ = json_object_get(root, "bipolar");
		lane.bipolar = !bipolarJ || json_boolean_value(bipolarJ);
		json_t* minJ = json_object_get(root, "min");
		json_t* maxJ = json_object_get(root, "max");
		float lo = oldPatch ? oldMin[i] : minVolts(i), hi = oldPatch ? oldMax[i] : maxVolts(i);
		if (minJ)
			lo = clamp((float) json_number_value(minJ), -MAX_VOLTS, MAX_VOLTS);
		if (maxJ)
			hi = clamp((float) json_number_value(maxJ), 0.f, MAX_VOLTS);
		lo = lane.bipolar ? std::min(lo, 0.f) : std::max(lo, 0.f);
		if (oldPatch || minJ || maxJ)
			setRange(i, std::max(std::fabs(lo), hi));
		else if (json_t* j = json_object_get(root, "range"))
			setRange(i, json_number_value(j));
		std::fill(lane.points.begin(), lane.points.end(), 0.f);
		int count = std::min((int) bytes.size() / 2, MAX_POINTS);
		for (int k = 0; k < count; k++) {
			int v = std::min(bytes[2 * k] | (bytes[2 * k + 1] << 8), 65534);
			if (!heights)
				lane.points[k] = (v - 32767) / 32767.f * MAX_VOLTS;
			else if (!lane.bipolar)
				lane.points[k] = lo + v / 65534.f * (hi - lo);
			else
				lane.points[k] = (v >= 32767 ? hi : -lo) * (v - 32767) / 32767.f;
		}
		lane.remeasure();
		return true;
	}

	json_t* dataToJson() override {
		json_t* root = json_object();
		// 2: lanes have RANGE and DEPTH instead of MIN and MAX.
		// 3: lanes with SYNC off are in time, not beats. They are marked "free".
		json_object_set_new(root, "format", json_integer(3));
		json_t* lanesJ = json_array();
		for (int i = 0; i < NUM_LANES; i++) {
			json_t* laneJ = shapeToJson(i);
			json_object_set_new(laneJ, "sync", json_boolean(lanes[i].sync));
			json_object_set_new(laneJ, "direction", json_integer(recFromZero && recLane == i ? recDirection : lanes[i].direction));
			json_array_append_new(lanesJ, laneJ);
		}
		json_object_set_new(root, "lanes", lanesJ);
		json_t* triggersJ = json_array();
		for (int n = 0; n < MAX_TRIGGERS; n++) {
			if (!triggers[n].active)
				continue;
			json_t* triggerJ = json_object();
			json_object_set_new(triggerJ, "input", json_integer(n));
			json_object_set_new(triggerJ, "lane", json_integer(triggers[n].lane));
			json_t* beatsJ = json_array();
			for (int k = 0; k < triggers[n].count; k++)
				json_array_append_new(beatsJ, json_real(triggers[n].beats[k]));
			json_object_set_new(triggerJ, "beats", beatsJ);
			json_object_set_new(triggerJ, "jack", json_real(triggers[n].jack));
			json_array_append_new(triggersJ, triggerJ);
		}
		json_object_set_new(root, "triggers", triggersJ);
		json_object_set_new(root, "selected", json_integer(selected));
		json_object_set_new(root, "expanded", json_boolean(expanded));
		json_object_set_new(root, "running", json_boolean(running));
		json_object_set_new(root, "stopped", json_boolean(stopped));
		json_object_set_new(root, "countIn", json_boolean(countIn));
		json_object_set_new(root, "countInBars", json_integer(countInBars));
		json_object_set_new(root, "recSnap", json_real(recSnap));
		json_object_set_new(root, "markerSnap", json_real(markerSnap));
		json_object_set_new(root, "pulsesPerBeat", json_integer(pulsesPerBeat));
		return root;
	}

	void dataFromJson(json_t* root) override {
		recState = REC_OFF;
		recFromZero = false;
		holdUntil = 0.0;
		double unitsPerBeat[NUM_LANES] = {1.0, 1.0, 1.0, 1.0};
		json_t* lanesJ = json_object_get(root, "lanes");
		for (int i = 0; i < NUM_LANES && i < (int) json_array_size(lanesJ); i++) {
			json_t* laneJ = json_array_get(lanesJ, i);
			if (oldPatch) {
				setRange(i, std::max(std::fabs(oldMin[i]), oldMax[i]));
				params[DEPTH_PARAM + i].setValue(1.f);
			}
			shapeFromJson(i, laneJ);
			// Before format 3, lanes with SYNC off were in beats too.
			bool free = json_boolean_value(json_object_get(laneJ, "free"));
			lanes[i].sync = !free;
			lanes[i].content = free ? clampBeats(json_number_value(json_object_get(laneJ, "content")), 0.0, MAX_UNITS) : 0.0;
			lanes[i].syncWarning = 0.f;
			if (json_t* j = json_object_get(laneJ, "direction"))
				lanes[i].direction = clamp((int) json_integer_value(j), 0, NUM_DIRECTIONS - 1);
			// Params load first, so the LENGTH knob is already where it was saved.
			if (json_t* j = json_object_get(laneJ, "beats")) {
				double beats = json_number_value(j);
				lanes[i].exactBeats = 0.0;
				if (beats > 0.0 && !noLength(i) && std::fabs(beats - lengthOf(i)) > 1e-9)
					setLength(i, beats);
			}
			json_t* syncJ = json_object_get(laneJ, "sync");
			if (!free && syncJ && !json_boolean_value(syncJ))
				unitsPerBeat[i] = freeLane(i, 60.0 / params[BPM_PARAM].getValue(), params[SPEED_PARAM + i].getValue());
			lanes[i].octaves = knobOctaves(i);
			lanes[i].length = lengthOf(i);
		}
		Triggers loaded;
		size_t index;
		json_t* triggerJ;
		json_array_foreach(json_object_get(root, "triggers"), index, triggerJ) {
			int n = json_integer_value(json_object_get(triggerJ, "input"));
			if (n < 0 || n >= MAX_TRIGGERS)
				continue;
			loaded[n].active = true;
			loaded[n].lane = clamp((int) json_integer_value(json_object_get(triggerJ, "lane")), 0, NUM_LANES - 1);
			json_t* beatsJ = json_object_get(triggerJ, "beats");
			loaded[n].count = clamp((int) json_array_size(beatsJ), 1, MAX_MARKERS);
			for (int k = 0; k < loaded[n].count; k++) {
				// A single number is from before there were child markers.
				json_t* j = json_is_array(beatsJ) ? json_array_get(beatsJ, k) : beatsJ;
				loaded[n].beats[k] = clampBeats(json_number_value(j), 0.0, MAX_UNITS);
			}
			loaded[n].jack = clamp((float) json_number_value(json_object_get(triggerJ, "jack")), 0.f, 1.f);
		}
		for (int i = 0; i < NUM_LANES; i++)
			if (unitsPerBeat[i] != 1.0)
				scaleTriggers(loaded, i, unitsPerBeat[i]);
		triggers = loaded;
		std::fill(nextMarker, nextMarker + MAX_TRIGGERS, 0);
		if (json_t* j = json_object_get(root, "selected"))
			selected = clamp((int) json_integer_value(j), 0, NUM_LANES - 1);
		if (json_t* j = json_object_get(root, "expanded"))
			expanded = json_boolean_value(j);
		if (json_t* j = json_object_get(root, "running"))
			running = json_boolean_value(j);
		stopped = json_boolean_value(json_object_get(root, "stopped"));
		countInBars = json_integer_value(json_object_get(root, "countInBars")) == 2 ? 2 : 1;
		recSnap = snapFromJson(json_object_get(root, "recSnap"));
		markerSnap = snapFromJson(json_object_get(root, "markerSnap"));
		if (json_t* j = json_object_get(root, "countIn"))
			countIn = json_boolean_value(j);
		// REC MODE used to be buttons. Before those, the record length knob turned all the way down meant open.
		if (json_t* loopJ = json_object_get(root, "loopRec")) {
			json_t* openJ = json_object_get(root, "openRec");
			bool open = openJ ? json_boolean_value(openJ) : params[OLD_REC_LENGTH_PARAM].getValue() < 0.5f;
			params[REC_MODE_PARAM].setValue(open ? MODE_OPEN : json_boolean_value(loopJ) ? MODE_LOOP : MODE_ONCE);
		}
		if (json_t* j = json_object_get(root, "pulsesPerBeat"))
			pulsesPerBeat = clamp((int) json_integer_value(j), 1, 96);
	}
};


#include "LonghandWidget.hpp"


Model* modelLonghand = createModel<Longhand, LonghandWidget>("Longhand");
