// Four LFOs drawn freehand on a big screen, or recorded with a knob.
#include "house_style.hpp"
#include <osdialog.h>
#include <array>
#include <atomic>
#include <functional>


static const int NUM_LANES = 4;
/** Shapes are stored per beat, so LENGTH reveals or hides part of a lane without stretching it. */
static const int POINTS_PER_BEAT = 192;
static const int MAX_BEATS = 256;  // 64 bars of 4/4
static const int MAX_POINTS = MAX_BEATS * POINTS_PER_BEAT;
static const int BEATS_PER_BAR = 4;
static const int COUNT_IN_BEATS = 2 * BEATS_PER_BAR;
/** Trigger inputs the user can add above the screen, shared by all the lanes. */
static const int MAX_TRIGGERS = 16;
/** Places each of them can step through. */
static const int MAX_MARKERS = 16;
/** Space a trigger's jack takes up, as a fraction of the bar: 8.3 mm of 193.2 mm. */
static const float JACK_GAP = 8.3f / 193.2f;
static const float MAX_VOLTS = 10.f;
/** SPEED runs from /16 to x16, as a power of 2. */
static const float MAX_SPEED_OCTAVES = 4.f;
/** A reset this soon after a clock pulse belongs to that pulse, so the pulse is beat 1. Sequencers
often send both together, and one cable can arrive a sample or two late. */
static const float RESET_GRACE_SECONDS = 0.001f;

static const NVGcolor LANE_COLORS[NUM_LANES] = {
	nvgRGB(0x1e, 0x90, 0xff), nvgRGB(0xff, 0xb0, 0x00), nvgRGB(0x3d, 0xdc, 0x84), nvgRGB(0xff, 0x6f, 0xae),
};
static const NVGcolor COLOR_PLAY = nvgRGB(0x3d, 0xdc, 0x84);
static const NVGcolor COLOR_REC = nvgRGB(0xff, 0x3b, 0x30);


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
		ENUMS(MIN_PARAM, NUM_LANES),
		ENUMS(MAX_PARAM, NUM_LANES),
		BPM_PARAM,
		PLAY_PARAM,
		STOP_PARAM,
		REC_PARAM,
		RECORD_KNOB_PARAM,
		COUNT_IN_PARAM,
		REC_LENGTH_PARAM,
		REC_UNIT_PARAM,
		LOOP_REC_PARAM,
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
		/** Volts at each point, as drawn. MIN and MAX cut off what is outside them, but only on the way out. */
		std::vector<float> points;
		bool sync = true;
		bool bipolar = true;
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

		void remeasure() {
			scanning = true;
			scanIndex = 0;
			scanPeak = 0.f;
		}
		void clear() {
			std::fill(points.begin(), points.end(), 0.f);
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
	bool countIn = true;
	bool recInBars = true;
	bool loopRec = false;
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
		std::vector<float> points = std::vector<float>(MAX_POINTS);
		float lengthKnob = 0.f;
		double exactBeats = 0.0;
		float exactKnob = 0.f;
	};
	Take beforeTake;
	/** Set when a recording starts. The panel then adds it to Rack's undo history. */
	std::atomic<bool> takeStarted{false};

	RecordState recState = REC_OFF;
	int recLane = 0;
	double recStart = 0.0;    // master beat where recording begins
	double recPos = 0.0;      // beats into the lane
	double recBeats = 0.0;    // fixed length, or 0 for open-ended
	int recIndex = 0;         // last point written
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
			return m ? beatsText(m->lengthOf(paramId - LENGTH_PARAM)) : "";
		}
		/** Accepts "3 beats"; a plain number is bars. */
		void setDisplayValueString(std::string s) override {
			float v = std::atof(s.c_str());
			if (s.find("beat") == std::string::npos)
				v *= BEATS_PER_BAR;
			if (v > 0.f)
				setValue(std::log2(v));
		}
	};
	/** MIN and MAX stop at 0 V instead of crossing it, so zero stays in the middle of a bipolar lane
	and a unipolar lane never goes negative. */
	struct MinQuantity : ParamQuantity {
		void setValue(float v) override {
			Longhand* m = static_cast<Longhand*>(module);
			if (m)
				v = m->lanes[paramId - MIN_PARAM].bipolar ? std::min(v, 0.f) : std::max(v, 0.f);
			ParamQuantity::setValue(v);
		}
	};
	struct RecLengthQuantity : ParamQuantity {
		std::string getDisplayValueString() override {
			Longhand* m = static_cast<Longhand*>(module);
			return m ? m->recLengthText() : "";
		}
	};

	/** A place in a lane as bar, beat and hundredths of a beat. */
	static std::string placeName(double beats) {
		int beat = (int) beats;
		return string::f("%d.%d.%02d", beat / BEATS_PER_BAR + 1, beat % BEATS_PER_BAR + 1, (int) ((beats - beat) * 100));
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
				s += (k ? ", then " : "") + placeName(t.beats[k]);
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
			configParam<MinQuantity>(MIN_PARAM + i, -MAX_VOLTS, MAX_VOLTS, -5.f, lane + "minimum", " V");
			configParam(MAX_PARAM + i, 0.f, MAX_VOLTS, 5.f, lane + "maximum", " V");
			configInput(AMP_INPUT + i, lane + "amplitude CV (-10 V none, 0 V as drawn, +10 V full range)");
			configInput(LANE_RESET_INPUT + i, lane + "reset trigger");
			configOutput(LANE_OUTPUT + i, string::f("Lane %d", i + 1));
		}
		for (int n = 0; n < MAX_TRIGGERS; n++)
			configInput<TriggerInfo>(TRIGGER_INPUT + n);
		configParam(BPM_PARAM, 30.f, 300.f, 120.f, "Tempo without a clock", " BPM")->randomizeEnabled = false;
		configButton(PLAY_PARAM, "Play or pause");
		configButton(STOP_PARAM, "Stop (press again to go back to the start)");
		configButton(REC_PARAM, "Record the selected lane");
		configParam(RECORD_KNOB_PARAM, 0.f, 1.f, 0.5f, "Record knob", "%", 0.f, 100.f)->randomizeEnabled = false;
		configButton(COUNT_IN_PARAM, "Two-bar count-in");
		configParam<RecLengthQuantity>(REC_LENGTH_PARAM, 0.f, 64.f, 4.f, "Record length");
		getParamQuantity(REC_LENGTH_PARAM)->snapEnabled = true;
		getParamQuantity(REC_LENGTH_PARAM)->randomizeEnabled = false;
		configButton(REC_UNIT_PARAM, "Record length in beats or bars");
		configButton(LOOP_REC_PARAM, "Keep recording round the loop");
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
			lane.bipolar = true;
			lane.direction = FORWARD;
			lane.exactBeats = 0.0;
			lane.clear();
		}
		triggers = Triggers();
		selected = 0;
		expanded = false;
		running = true;
		countIn = true;
		recInBars = true;
		loopRec = false;
		viewCenter = 0.5f;
		pulsesPerBeat = 1;
		recState = REC_OFF;
		restartAll();
	}

	// ---- Settings as text and numbers -----------------------------------------------------------

	/** Speed as a power of 2. Synced lanes move in whole steps: /16, /8 ... x8, x16. */
	/** The speed set by the knob. */
	float knobOctaves(int i) {
		float x = params[SPEED_PARAM + i].getValue();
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

	std::string recLengthText() {
		int n = (int) std::round(params[REC_LENGTH_PARAM].getValue());
		if (n == 0)
			return "Open";
		return string::f("%d %s", n, recInBars ? (n == 1 ? "bar" : "bars") : (n == 1 ? "beat" : "beats"));
	}

	bool recordingOpen(int i) {
		return recState == REC_ON && recLane == i && recBeats == 0.0;
	}

	double lengthOf(int i) {
		if (recordingOpen(i))
			return MAX_BEATS;
		float knob = params[LENGTH_PARAM + i].getValue();
		if (lanes[i].exactBeats > 0.0 && knob == lanes[i].exactKnob)
			return lanes[i].exactBeats;
		return knobToBeats(knob);
	}

	void setLength(int i, double beats) {
		beats = clampBeats(beats, 1.0 / 16, (double) MAX_BEATS);
		float knob = clamp((float) std::log2(beats), 0.f, 8.f);
		params[LENGTH_PARAM + i].setValue(knob);
		lanes[i].exactBeats = beats;
		lanes[i].exactKnob = knob;
	}

	float minVolts(int i) {
		float v = params[MIN_PARAM + i].getValue();
		return lanes[i].bipolar ? std::min(v, 0.f) : std::max(v, 0.f);
	}

	float maxVolts(int i) {
		return params[MAX_PARAM + i].getValue();
	}

	/** Volts for a distance from zero. Bipolar lanes scale each half by its own knob. */
	float excursionToVolts(int i, float x) {
		if (lanes[i].bipolar)
			return x >= 0.f ? x * maxVolts(i) : -x * minVolts(i);
		return minVolts(i) + x * (maxVolts(i) - minVolts(i));
	}

	/** How far volts are from zero, as a fraction of the lane's range: -1..1 when bipolar, 0..1 when
	unipolar. Anything outside MIN and MAX is cut off. */
	float voltsToExcursion(int i, float volts) {
		float lo = minVolts(i), hi = maxVolts(i);
		if (!lanes[i].bipolar)
			return hi == lo ? 0.f : clamp((volts - lo) / (hi - lo), 0.f, 1.f);
		if (volts >= 0.f)
			return hi > 0.f ? std::min(volts / hi, 1.f) : 0.f;
		return lo < 0.f ? -std::min(volts / lo, 1.f) : 0.f;
	}

	/** Heights are places on the screen, 0 (bottom) to 1 (top). */
	float heightToVolts(int i, float height) {
		return excursionToVolts(i, lanes[i].bipolar ? 2.f * height - 1.f : height);
	}

	float voltsToHeight(int i, float volts) {
		float x = voltsToExcursion(i, volts);
		return lanes[i].bipolar ? 0.5f + 0.5f * x : x;
	}

	/** Switches between bipolar and unipolar. The drawn voltages stay the same, but a unipolar lane
	cuts off the ones below 0 V. */
	void setBipolar(int i, bool bipolar) {
		Lane& lane = lanes[i];
		if (lane.bipolar == bipolar)
			return;
		lane.bipolar = bipolar;
		if (!bipolar)
			params[MIN_PARAM + i].setValue(0.f);
		else
			params[MIN_PARAM + i].setValue(-maxVolts(i));
		lane.remeasure();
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
		if (wasClocked && (!running || awaitPulse))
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
			if (!fired || !t.active || (recState == REC_ON && recLane == t.lane))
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
		if (recState == REC_COUNT_IN)
			recStart = countIn ? COUNT_IN_BEATS : 0.0;
		else if (recState == REC_ON) {
			recPos = 0.0;
			recIndex = 0;
		}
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

	void pressRecord() {
		if (recState == REC_COUNT_IN) {
			recState = REC_OFF;
			return;
		}
		if (recState == REC_ON) {
			finishRecording();
			return;
		}
		recLane = selected;
		if (!running) {
			running = true;
			// Without a clock there is no beat to wait for.
			if (!wasClocked)
				master = std::ceil(master);
			holdForPulse();
		}
		if (countIn)
			recStart = std::ceil(master - 1e-9) + COUNT_IN_BEATS;
		else if (lanes[recLane].sync)
			recStart = std::ceil(master - 1e-9);
		else
			recStart = master;
		lastClickBeat = -1;
		recState = REC_COUNT_IN;
	}

	/** Copies a lane's picture and length. This runs as a recording starts, so it must not allocate. */
	void saveTake(int i, Take& take) {
		const Lane& lane = lanes[i];
		take.lane = i;
		std::copy(lane.points.begin(), lane.points.end(), take.points.begin());
		take.lengthKnob = params[LENGTH_PARAM + i].getValue();
		take.exactBeats = lane.exactBeats;
		take.exactKnob = lane.exactKnob;
	}

	void restoreTake(const Take& take) {
		// Undoing a recording that is still going calls it off.
		if (recState == REC_ON && recLane == take.lane)
			recState = REC_OFF;
		Lane& lane = lanes[take.lane];
		std::copy(take.points.begin(), take.points.end(), lane.points.begin());
		params[LENGTH_PARAM + take.lane].setValue(take.lengthKnob);
		lane.exactBeats = take.exactBeats;
		lane.exactKnob = take.exactKnob;
		lane.remeasure();
	}

	void beginRecording() {
		if (!takeStarted) {
			saveTake(recLane, beforeTake);
			takeStarted = true;
		}
		int n = (int) std::round(params[REC_LENGTH_PARAM].getValue());
		recBeats = n * (recInBars ? BEATS_PER_BAR : 1);
		if (recBeats > 0.0)
			setLength(recLane, recBeats);
		recPos = 0.0;
		recIndex = 0;
		recValue = recLast = params[RECORD_KNOB_PARAM].getValue();
		lanes[recLane].points[0] = heightToVolts(recLane, recValue);
		recState = REC_ON;
	}

	/** Writes the record knob from the last point written up to `beats`. */
	void writeUpTo(double beats) {
		std::vector<float>& points = lanes[recLane].points;
		int end = std::min((int) (beats * POINTS_PER_BEAT), MAX_POINTS - 1);
		if (end <= recIndex)
			return;
		for (int k = recIndex + 1; k <= end; k++)
			points[k] = heightToVolts(recLane, crossfade(recLast, recValue, float(k - recIndex) / (end - recIndex)));
		recIndex = end;
		recLast = recValue;
	}

	void finishRecording() {
		Lane& lane = lanes[recLane];
		recState = REC_OFF;
		if (recBeats == 0.0) {
			double beats = clampBeats(lane.sync ? std::max(1.0, std::round(recPos)) : recPos, 1.0 / 16, (double) MAX_BEATS);
			// Rounding up to the beat leaves a gap: hold the last value.
			int end = std::min((int) std::ceil(beats * POINTS_PER_BEAT), MAX_POINTS);
			for (int k = recIndex + 1; k < end; k++)
				lane.points[k] = heightToVolts(recLane, recValue);
			setLength(recLane, beats);
		}
		// Carry on playing from where the recording stopped, in the lane's own direction.
		double length = lengthOf(recLane);
		lane.length = length;
		lane.travelled = recPos;
		if (lane.direction == BACKWARD)
			lane.travelled = recPos < length ? length - recPos : recPos - length;
		lane.origin = master - lane.travelled / std::exp2((double) speedOctaves(recLane));
		lane.remeasure();
	}

	void processRecording(float dt, double masterDelta) {
		if (recState == REC_COUNT_IN && running && !awaitPulse && master >= recStart - 1e-9) {
			beginRecording();
			masterDelta = master - recStart;
		}
		if (recState != REC_ON)
			return;
		// Knob moves arrive in steps from the screen; round them off a little.
		recValue += (params[RECORD_KNOB_PARAM].getValue() - recValue) * std::min(1.f, dt / 0.008f);
		if (!running)
			return;
		double speed = std::exp2((double) speedOctaves(recLane));
		recPos += speed * (lanes[recLane].sync ? masterDelta : dt * params[BPM_PARAM].getValue() / 60.0);

		double length = recBeats > 0.0 ? recBeats : (double) MAX_BEATS;
		if (recPos < length) {
			writeUpTo(recPos);
			return;
		}
		int last = (int) std::round(length * POINTS_PER_BEAT) - 1;
		writeUpTo((last + 0.5) / POINTS_PER_BEAT);
		if (recBeats > 0.0 && loopRec) {
			recPos = std::fmod(recPos, length);
			recLast = recValue;
			lanes[recLane].points[0] = heightToVolts(recLane, recValue);
			recIndex = 0;
			writeUpTo(recPos);
		}
		else {
			finishRecording();
		}
	}

	/** Beats left before recording starts, or 0. */
	double countInLeft() {
		return recState == REC_COUNT_IN ? std::max(0.0, recStart - master) : 0.0;
	}

	float processClick(float dt) {
		if (recState == REC_COUNT_IN && running && !awaitPulse) {
			// Beat number within the count-in, 0 to 7. Before it starts this is negative.
			int64_t beat = COUNT_IN_BEATS - (int64_t) std::ceil(recStart - master - 1e-9);
			if (countIn && beat >= 0 && beat < COUNT_IN_BEATS && beat != lastClickBeat) {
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

	bool pressed(int param) {
		return buttons[param].process(params[param].getValue() > 0.5f);
	}

	/** Pausing also ends a recording, or calls off its count-in. */
	void pause() {
		if (recState == REC_ON)
			finishRecording();
		recState = REC_OFF;
		running = false;
	}

	void processButtons() {
		for (int i = 0; i < NUM_LANES; i++) {
			Lane& lane = lanes[i];
			if (pressed(SELECT_PARAM + i))
				selected = i;
			bool recordingThis = recState == REC_ON && recLane == i;
			if (pressed(SYNC_PARAM + i) && !recordingThis) {
				// Leaving the clock carries on from the same place; joining it lines up with beat 1.
				lane.travelled = travelledBeats(i);
				lane.origin = 0.0;
				lane.sync = !lane.sync;
				lane.octaves = knobOctaves(i);
			}
			if (pressed(DIR_PARAM + i)) {
				// Turn round on the spot, from wherever the cursor is.
				followLength(i, lengthOf(i));
				double p = foldPosition(travelledBeats(i), lane.length, lane.direction);
				lane.direction = (lane.direction + 1) % NUM_DIRECTIONS;
				seek(i, p);
			}
			if (pressed(POLARITY_PARAM + i) && !recordingThis)
				setBipolar(i, !lane.bipolar);
		}
		if (pressed(PLAY_PARAM)) {
			if (running) {
				pause();
			}
			else {
				running = true;
				holdForPulse();
			}
		}
		if (pressed(STOP_PARAM)) {
			if (running)
				pause();
			else
				restartAll();
		}
		if (pressed(REC_PARAM))
			pressRecord();
		if (pressed(COUNT_IN_PARAM))
			countIn = !countIn;
		if (pressed(REC_UNIT_PARAM))
			recInBars = !recInBars;
		if (pressed(LOOP_REC_PARAM))
			loopRec = !loopRec;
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

	/** -10 V flattens the shape, 0 V leaves it as drawn, +10 V grows it until its peak fills the range. */
	float applyAmplitude(int i, float x) {
		if (!inputs[AMP_INPUT + i].isConnected())
			return x;
		float cv = clamp(inputs[AMP_INPUT + i].getVoltage() / 10.f, -1.f, 1.f);
		if (cv <= 0.f)
			return x * (1.f + cv);
		float peak = lanes[i].peak;
		if (peak < 1e-4f)
			return x;
		return clamp(x * crossfade(1.f, 1.f / peak, cv), -1.f, 1.f);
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
		processRecording(dt, master - before);
		processTriggers();
		outputs[CLICK_OUTPUT].setVoltage(processClick(dt));

		for (int i = 0; i < NUM_LANES; i++) {
			Lane& lane = lanes[i];
			bool recordingThis = recState == REC_ON && recLane == i;
			if (laneResetTrigger[i].process(inputs[LANE_RESET_INPUT + i].getVoltage(), 0.1f, 1.f) && !recordingThis)
				restartLane(i);
			followSpeedKnob(i, before);
			if (running && !lane.sync)
				lane.travelled += dt * params[BPM_PARAM].getValue() / 60.0 * std::exp2((double) speedOctaves(i));

			double length = lengthOf(i);
			float volts;
			if (recordingThis) {
				lane.position = recPos;
				volts = heightToVolts(i, recValue);
			}
			else {
				followLength(i, length);
				lane.position = foldPosition(travelledBeats(i), length, lane.direction);
				volts = voltsAt(i, lane.position, length);
				measurePeak(i, length);
			}
			float x = applyAmplitude(i, voltsToExcursion(i, volts));
			outputs[LANE_OUTPUT + i].setVoltage(clamp(excursionToVolts(i, x), -MAX_VOLTS, MAX_VOLTS));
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
		json_object_set_new(root, "volts", json_string(string::toBase64(bytes).c_str()));
		return root;
	}

	/** Loads a drawing, its polarity, and its range if it has one, but not its length. Returns false if
	it isn't a drawing. Early versions saved heights between MIN and MAX as "points", not volts. */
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
		if (json_t* j = json_object_get(root, "min"))
			params[MIN_PARAM + i].setValue(clamp((float) json_number_value(j), -MAX_VOLTS, MAX_VOLTS));
		if (json_t* j = json_object_get(root, "max"))
			params[MAX_PARAM + i].setValue(clamp((float) json_number_value(j), 0.f, MAX_VOLTS));
		std::fill(lane.points.begin(), lane.points.end(), 0.f);
		int count = std::min((int) bytes.size() / 2, MAX_POINTS);
		for (int k = 0; k < count; k++) {
			int v = std::min(bytes[2 * k] | (bytes[2 * k + 1] << 8), 65534);
			// In a patch, the MIN and MAX knobs have already loaded.
			lane.points[k] = heights ? heightToVolts(i, v / 65534.f) : (v - 32767) / 32767.f * MAX_VOLTS;
		}
		lane.remeasure();
		return true;
	}

	json_t* dataToJson() override {
		json_t* root = json_object();
		json_t* lanesJ = json_array();
		for (int i = 0; i < NUM_LANES; i++) {
			json_t* laneJ = shapeToJson(i);
			json_object_set_new(laneJ, "sync", json_boolean(lanes[i].sync));
			json_object_set_new(laneJ, "direction", json_integer(lanes[i].direction));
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
		json_object_set_new(root, "countIn", json_boolean(countIn));
		json_object_set_new(root, "recInBars", json_boolean(recInBars));
		json_object_set_new(root, "loopRec", json_boolean(loopRec));
		json_object_set_new(root, "pulsesPerBeat", json_integer(pulsesPerBeat));
		return root;
	}

	void dataFromJson(json_t* root) override {
		recState = REC_OFF;
		json_t* lanesJ = json_object_get(root, "lanes");
		for (int i = 0; i < NUM_LANES && i < (int) json_array_size(lanesJ); i++) {
			json_t* laneJ = json_array_get(lanesJ, i);
			shapeFromJson(i, laneJ);
			if (json_t* j = json_object_get(laneJ, "sync"))
				lanes[i].sync = json_boolean_value(j);
			lanes[i].octaves = knobOctaves(i);
			if (json_t* j = json_object_get(laneJ, "direction"))
				lanes[i].direction = clamp((int) json_integer_value(j), 0, NUM_DIRECTIONS - 1);
			// Params load first, so the LENGTH knob is already where it was saved.
			if (json_t* j = json_object_get(laneJ, "beats")) {
				double beats = json_number_value(j);
				lanes[i].exactBeats = 0.0;
				if (beats > 0.0 && std::fabs(beats - lengthOf(i)) > 1e-9)
					setLength(i, beats);
			}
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
				loaded[n].beats[k] = clampBeats(json_number_value(j), 0.0, MAX_BEATS);
			}
			loaded[n].jack = clamp((float) json_number_value(json_object_get(triggerJ, "jack")), 0.f, 1.f);
		}
		triggers = loaded;
		std::fill(nextMarker, nextMarker + MAX_TRIGGERS, 0);
		if (json_t* j = json_object_get(root, "selected"))
			selected = clamp((int) json_integer_value(j), 0, NUM_LANES - 1);
		if (json_t* j = json_object_get(root, "expanded"))
			expanded = json_boolean_value(j);
		if (json_t* j = json_object_get(root, "running"))
			running = json_boolean_value(j);
		if (json_t* j = json_object_get(root, "countIn"))
			countIn = json_boolean_value(j);
		if (json_t* j = json_object_get(root, "recInBars"))
			recInBars = json_boolean_value(j);
		if (json_t* j = json_object_get(root, "loopRec"))
			loopRec = json_boolean_value(j);
		if (json_t* j = json_object_get(root, "pulsesPerBeat"))
			pulsesPerBeat = clamp((int) json_integer_value(j), 1, 96);
	}
};


#include "LonghandWidget.hpp"


Model* modelLonghand = createModel<Longhand, LonghandWidget>("Longhand");
