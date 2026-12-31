#include "house_style.hpp"


// EVAN'S HOWL: four chiptune oscillators after the Mutable Instruments Edges
// manual. Channels 1-3 are pulse waves with fixed widths or a CV-controlled width; channel 4 is a
// sine, triangle, NES-style triangle or one of three noises. Each channel has a gate input (a
// binary VCA, or the clock of a short recorded sequence), a 1V/oct input normalled down from the
// channel above, an FM input, its own output and a mixer level. Channel 1 can hard-sync channel 2
// and ring-modulate channels 2 and 3.
//
// Channel 4's shapes, noise clocking, shift registers and levels follow the Edges firmware
// (Copyright 2012 Emilie Gillet, GPL-3.0-or-later): github.com/pichenettes/eurorack, edges/.

static const int NUM_CHANNELS = 4;
static const int MAX_STEPS = 8;
static const int NUM_WAVES = 6;
/** A gate is high above 0.7 V. */
static const float GATE_HIGH = 0.7f;
static const float GATE_LOW = 0.5f;
/** How long a WAVE button is held to enter or leave settings mode. */
static const float HOLD_SECONDS = 1.f;
/** Individual outputs are +/-5 V. */
static const float OUT_VOLTS = 5.f;
/** Edges AC-couples every output through 10 uF into 10k: 1 / (2 pi 10k 10u) = 1.6 Hz. */
static const float OUTPUT_COUPLING_HZ = 1.59f;

static const char* PULSE_NAMES[NUM_WAVES] = {"50%", "66%", "75%", "87%", "95%", "PWM"};
/** Fraction of the cycle that is high for each fixed width, as on Edges: the timer's compare value
is pw/256 of the period with pw = 128, 85, 64, 32, 13. Edges names them by the other half (66% is a
34% pulse), which sounds the same. */
static const float PULSE_WIDTHS[NUM_WAVES - 1] = {128 / 256.f, 85 / 256.f, 64 / 256.f, 32 / 256.f, 13 / 256.f};
static const int PWM_WAVE = NUM_WAVES - 1;

/** Pulse width (fraction of the cycle that is high) for a CV in PWM mode, as on Edges v2: the MOD
jack covers +/-5 V across the ADC, the firmware turns that into a width value of 0-255 clamped to
6-250, and the high time is value/256. So 0 V is a square wave, and the pulse thins out evenly
towards both ends: about 2.3% high at -5 V and 97.7% at +5 V. */
static inline float pwmWidth(float cv) {
	float value = clamp((cv + 5.f) / 10.f * 256.f, 6.f, 250.f);
	return value / 256.f;
}

/** Channel 4's shapes, in the firmware's order. */
enum Wave4 {
	WAVE4_TRIANGLE,
	WAVE4_NES_TRIANGLE,
	WAVE4_PITCHED_NOISE,
	WAVE4_NES_NOISE_LONG,
	WAVE4_NES_NOISE_SHORT,
	WAVE4_SINE,
};
static const char* WAVE4_NAMES[NUM_WAVES] = {"TRI", "NES TRI", "NOISE", "NOISE L", "NOISE S", "SINE"};
static const char* WAVE4_MENU_NAMES[NUM_WAVES] = {
	"Triangle", "NES triangle", "Pitched noise", "NES noise, long", "NES noise, short", "Sine (an octave up)"};
/** In the firmware the noises and the sine run at twice the note frequency: the noise shift
registers step twice per note cycle, and the sine plays an octave above the triangles. */
static const float DOUBLE_RATE = 2.f;
/** Output levels as fractions of full scale, from the firmware's 12-bit DAC codes (0-4095): the NES
noises are 768 or 3327, and the pitched noise spans 512-3581. */
static const float NES_NOISE_LEVEL = (3327.f - 2047.5f) / 2047.5f;

/** Band-limited steps. The MetaModule SDK only has precomputed minBLEP tables, and maps
MinBlepGenerator<16, 32> to a lighter 4-zero-crossing table to save CPU. */
#ifdef METAMODULE
using Blep = dsp::MinBlepGenerator<16, 32, float>;
#else
using Blep = dsp::MinBlepGenerator<16, 16, float>;
#endif


/** A band-limited pulse wave that works like an Edges timer channel: an XMEGA timer in dual-slope
PWM mode, counting up from BOTTOM to TOP and back down. Phase 0 is BOTTOM and 0.5 is TOP. The output
is set at BOTTOM and cleared on compare match, so it is high while the count is below the compare
value: a pulse centred on BOTTOM, high for phase < w/2 and phase >= 1 - w/2.

- Pulse width and gate are written to buffered registers that take effect at BOTTOM. A closed gate
  writes a compare value of 0, which holds the output low.
- topTau reports when the counter reached TOP, which is when Edges fires its sync interrupt.
- restart() is the timer's RESTART command used for sync: the count goes back to BOTTOM, mid-pulse.

Edges is not band-limited (its timers switch a pin at exact times), so the edges get minBLEPs. */
struct PulseOsc {
	float phase = 0.f;
	Blep blep;
	/** When the counter reached TOP during process(), as a fraction of the sample (0 to 1), or -1. */
	float topTau = -1.f;
	/** The width and gate in effect, and the buffered ones that take over at the next BOTTOM. */
	float width = 0.5f;
	bool gate = true;
	float pendingWidth = 0.5f;
	bool pendingGate = true;

	float levelAt(float ph) const {
		if (!gate)
			return -1.f;
		return (ph < 0.5f * width || ph >= 1.f - 0.5f * width) ? 1.f : -1.f;
	}

	void insert(float tau, float jump) {
		// insertDiscontinuity() wants -1 < p <= 0.
		if (jump != 0.f)
			blep.insertDiscontinuity(clamp(tau - 1.f, -0.9999f, 0.f), jump);
	}

	/** Back to BOTTOM at tau, copying the buffered width and gate. */
	void toBottom(float tau) {
		float before = levelAt(phase);
		gate = pendingGate;
		width = pendingWidth;
		phase = 0.f;
		insert(tau, levelAt(0.f) - before);
	}

	/** Moves from tau0 to tau1 (fractions of the current sample), handling each edge, TOP and BOTTOM
	in order. */
	void advance(float tau0, float tau1, float dt) {
		float t = tau0;
		for (int guard = 0; guard < 16; guard++) {
			// The next point of interest after the current phase.
			float fall = 0.5f * width, rise = 1.f - 0.5f * width;
			float next = 1.f;
			if (phase < rise)
				next = rise;
			if (phase < 0.5f)
				next = 0.5f;
			if (phase < fall)
				next = fall;
			float tNext = t + (next - phase) / dt;
			if (tNext > tau1) {
				phase += dt * (tau1 - t);
				return;
			}
			t = tNext;
			if (next >= 1.f) {
				phase = 1.f;
				toBottom(t);
				continue;
			}
			float before = levelAt(phase);
			phase = next;
			insert(t, levelAt(phase) - before);
			if (next == 0.5f)
				topTau = t;
		}
	}

	/** One sample. syncTau is where a sync restart happens (0 to 1), or negative for none. Returns
	-1 to 1. */
	float process(float dt, float syncTau = -1.f) {
		topTau = -1.f;
		if (syncTau >= 0.f) {
			advance(0.f, syncTau, dt);
			toBottom(syncTau);
			advance(syncTau, 1.f, dt);
		}
		else {
			advance(0.f, 1.f, dt);
		}
		return levelAt(phase) + blep.process();
	}
};


/** Channel 4: triangles, noises and sine, as in the Edges firmware. */
struct WaveOsc {
	float phase = 0.f;
	/** Clocks the noise shift registers at twice the note frequency, at most once per sample. */
	float noisePhase = 0.f;
	/** The NES noise register (15 bits) and the pitched noise register (16-bit Galois), both
	seeded with 1 as in the firmware. */
	uint16_t nesLfsr = 1;
	uint16_t galoisLfsr = 1;
	float nesOut = NES_NOISE_LEVEL;
	float pitchedOut = 0.f;
	Blep blep;

	/** The NES triangle: 32 steps a cycle, rising through 16 levels and falling back. */
	static int nesLevel(int step) {
		step &= 31;
		return step < 16 ? step : 31 - step;
	}

	void stepNoise(int wave) {
		// NES noise: shift right, feeding bit 0 XOR bit 1 (long, 32767 steps) or bit 0 XOR bit 6
		// (short, 93 steps) into bit 14. The output is low when the fed-back bit is 1.
		int tap = wave == WAVE4_NES_NOISE_SHORT ? 6 : 1;
		uint16_t bit = (nesLfsr ^ (nesLfsr >> tap)) & 1;
		nesLfsr = (nesLfsr >> 1) | (bit << 14);
		nesOut = bit ? -NES_NOISE_LEVEL : NES_NOISE_LEVEL;

		// Pitched noise: a 16-bit Galois register with taps 0xB400. Its low 12 bits, squeezed into
		// 512-3581, are held until the next clock.
		galoisLfsr = (galoisLfsr >> 1) ^ (-(galoisLfsr & 1) & 0xB400);
		int code = 512 + (((galoisLfsr & 0x0fff) * 3) >> 2);
		pitchedOut = (code - 2047.5f) / 2047.5f;
	}

	float process(float dt, int wave) {
		float oldPhase = phase;
		phase += dt;

		if (wave == WAVE4_NES_TRIANGLE) {
			// Band-limit the staircase: a minBLEP at each step edge crossed during this sample.
			int first = (int) (oldPhase * 32.f) + 1;
			int last = (int) (phase * 32.f);
			for (int b = first; b <= last; b++) {
				float tau = (b / 32.f - oldPhase) / dt;
				float jump = (nesLevel(b) - nesLevel(b - 1)) / 7.5f;
				if (jump != 0.f)
					blep.insertDiscontinuity(clamp(tau - 1.f, -0.9999f, 0.f), jump);
			}
		}
		if (phase >= 1.f)
			phase -= std::floor(phase);

		noisePhase += DOUBLE_RATE * dt;
		if (noisePhase >= 1.f) {
			noisePhase -= std::floor(noisePhase);
			stepNoise(wave);
		}

		switch (wave) {
			case WAVE4_TRIANGLE:
				return 1.f - 4.f * std::fabs(phase - 0.5f);
			case WAVE4_NES_TRIANGLE: {
				int step = std::min((int) (phase * 32.f), 31);
				return nesLevel(step) / 7.5f - 1.f + blep.process();
			}
			case WAVE4_PITCHED_NOISE:
				return pitchedOut;
			case WAVE4_NES_NOISE_LONG:
			case WAVE4_NES_NOISE_SHORT:
				return nesOut;
			default:
				// An octave above the note, like the firmware's sine.
				return std::sin(2.f * M_PI * DOUBLE_RATE * phase);
		}
	}
};


struct EvansHowl : Module {
	enum ParamId {
		ENUMS(FREQ_PARAM, NUM_CHANNELS),
		ENUMS(LEVEL_PARAM, NUM_CHANNELS),
		ENUMS(WAVE_PARAM, NUM_CHANNELS),
		SYNC12_PARAM,
		RING12_PARAM,
		RING13_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		ENUMS(GATE_INPUT, NUM_CHANNELS),
		ENUMS(VOCT_INPUT, NUM_CHANNELS),
		ENUMS(MOD_INPUT, NUM_CHANNELS),
		INPUTS_LEN
	};
	enum OutputId {
		ENUMS(OUT_OUTPUT, NUM_CHANNELS),
		MIX_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		ENUMS(CHANNEL_LIGHT, NUM_CHANNELS),
		LIGHTS_LEN
	};

	enum Mode {
		MODE_PLAY,
		MODE_SETTINGS,
		MODE_RECORD,
	};

	// Saved state.
	int wave[NUM_CHANNELS] = {};
	bool quantize[NUM_CHANNELS] = {};
	bool seqOn[NUM_CHANNELS] = {};
	/** Recorded sequences, in volts relative to the first step. */
	float seq[NUM_CHANNELS][MAX_STEPS] = {};
	int seqLen[NUM_CHANNELS] = {};

	// Runtime state.
	PulseOsc pulse[3];
	WaveOsc osc4;
	dsp::SchmittTrigger gateTrigger[NUM_CHANNELS];
	int seqStep[NUM_CHANNELS] = {};
	bool buttonHeld[NUM_CHANNELS] = {};
	float holdTime[NUM_CHANNELS] = {};
	bool holdFired[NUM_CHANNELS] = {};
	Mode mode = MODE_PLAY;
	/** The channel being set up in settings or record mode. */
	int selected = 0;
	int recStep = 0;
	float recPitch[MAX_STEPS] = {};
	float blinkPhase = 0.f;
	dsp::ClockDivider lightDivider;
	dsp::RCFilter outputCoupling[NUM_CHANNELS];

	/** The MetaModule-only version for players without the button expander: four waveform knobs
	instead of the buttons, and no settings mode or sequencer. */
	const bool waveKnobs;

	EvansHowl(bool waveKnobs = false) : waveKnobs(waveKnobs) {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		for (int i = 0; i < NUM_CHANNELS; i++) {
			std::string n = string::f("Channel %d", i + 1);
			configParam(FREQ_PARAM + i, -3.f, 3.f, 0.f, n + " frequency", " Hz", 2.f, dsp::FREQ_C4);
			configParam(LEVEL_PARAM + i, 0.f, 1.f, 1.f, n + " mix level", "%", 0.f, 100.f);
			if (waveKnobs) {
				std::vector<std::string> names;
				for (int w = 0; w < NUM_WAVES; w++)
					names.push_back(i < 3 ? PULSE_NAMES[w] : WAVE4_MENU_NAMES[w]);
				configSwitch(WAVE_PARAM + i, 0.f, NUM_WAVES - 1, 0.f, n + " waveform", names);
			}
			else
				configButton(WAVE_PARAM + i, n + " waveform (hold for settings)");
			configInput(GATE_INPUT + i, n + " gate");
			configInput(VOCT_INPUT + i, n + " 1V/octave pitch");
			configInput(MOD_INPUT + i, i < 3 ? n + " FM (pulse width in PWM mode: 0 V square, thinnest at +/-5 V)" : n + " FM");
			configOutput(OUT_OUTPUT + i, n);
			configLight(CHANNEL_LIGHT + i, n);
		}
		inputInfos[GATE_INPUT + 1]->description = "Normalled from channel 1";
		inputInfos[GATE_INPUT + 2]->description = "Normalled from channel 2";
		inputInfos[GATE_INPUT + 3]->description = "Normalled from channel 3";
		inputInfos[VOCT_INPUT + 1]->description = "Normalled from channel 1";
		inputInfos[VOCT_INPUT + 2]->description = "Normalled from channel 2";
		inputInfos[VOCT_INPUT + 3]->description = "Normalled from channel 3";
		outputInfos[OUT_OUTPUT + 0]->description = "Patching it takes the channel out of the mix";
		outputInfos[OUT_OUTPUT + 1]->description = "Patching it takes the channel out of the mix";
		outputInfos[OUT_OUTPUT + 2]->description = "Patching it takes the channel out of the mix";
		outputInfos[OUT_OUTPUT + 3]->description = "Patching it takes the channel out of the mix";
		configSwitch(SYNC12_PARAM, 0.f, 1.f, 0.f, "Channel 1 hard-syncs channel 2", {"Off", "On"});
		configSwitch(RING12_PARAM, 0.f, 1.f, 0.f, "Channel 1 ring-modulates channel 2", {"Off", "On"});
		configSwitch(RING13_PARAM, 0.f, 1.f, 0.f, "Channel 1 ring-modulates channel 3", {"Off", "On"});
		configOutput(MIX_OUTPUT, "Mix");
		lightDivider.setDivision(32);
		onSampleRateChange();
	}

	void onSampleRateChange() override {
		float sampleRate = APP->engine->getSampleRate();
		for (int c = 0; c < NUM_CHANNELS; c++)
			outputCoupling[c].setCutoffFreq(OUTPUT_COUPLING_HZ / sampleRate);
	}

	void onReset() override {
		for (int i = 0; i < NUM_CHANNELS; i++) {
			wave[i] = 0;
			quantize[i] = false;
			seqOn[i] = false;
			seqLen[i] = 0;
			seqStep[i] = 0;
		}
		mode = MODE_PLAY;
	}

	/** The first patched jack at or above channel i (inputs are normalled down the panel), or -1. */
	int normalledInput(int firstId, int i) {
		for (int j = i; j >= 0; j--)
			if (inputs[firstId + j].isConnected())
				return firstId + j;
		return -1;
	}

	void clearSequence(int c) {
		seqLen[c] = 0;
		seqStep[c] = 0;
	}

	// Buttons.

	void onShortPress(int b) {
		if (mode == MODE_PLAY) {
			wave[b] = (wave[b] + 1) % NUM_WAVES;
		}
		else if (mode == MODE_SETTINGS) {
			if (b == 0)
				quantize[selected] ^= true;
			else if (b == 1) {
				seqOn[selected] ^= true;
				seqStep[selected] = 0;
			}
			else if (b == 2) {
				mode = MODE_RECORD;
				recStep = 0;
			}
			// Button 4 starts calibration on the hardware; Rack needs none.
		}
		else if (mode == MODE_RECORD) {
			// The current step is shown on LED (recStep % 4). The next LED's button stores this step
			// and moves on; the current LED's button stores it and ends the sequence.
			int current = recStep % 4;
			int next = (recStep + 1) % 4;
			if (b == next || b == current) {
				recPitch[recStep] = currentKnobPitch(selected);
				bool stop = b == current || recStep + 1 >= MAX_STEPS;
				recStep++;
				if (stop)
					finishRecording();
			}
		}
	}

	void onLongPress(int b) {
		if (mode == MODE_PLAY) {
			mode = MODE_SETTINGS;
			selected = b;
		}
		else {
			// Leaving record mode this way discards the take.
			mode = MODE_PLAY;
		}
	}

	void finishRecording() {
		int c = selected;
		seqLen[c] = recStep;
		for (int s = 0; s < recStep; s++)
			seq[c][s] = recPitch[s] - recPitch[0];
		seqStep[c] = 0;
		seqOn[c] = true;
		mode = MODE_PLAY;
	}

	/** FREQ knob plus 1V/oct input, quantized if the channel is set to. */
	float currentKnobPitch(int c) {
		float pitch = params[FREQ_PARAM + c].getValue();
		int voct = normalledInput(VOCT_INPUT, c);
		if (voct >= 0)
			pitch += inputs[voct].getVoltage();
		return pitch;
	}

	void processButtons(float dt) {
		for (int b = 0; b < NUM_CHANNELS; b++) {
			bool down = params[WAVE_PARAM + b].getValue() > 0.f;
			if (down && !buttonHeld[b]) {
				holdTime[b] = 0.f;
				holdFired[b] = false;
			}
			if (down) {
				holdTime[b] += dt;
				if (!holdFired[b] && holdTime[b] >= HOLD_SECONDS) {
					holdFired[b] = true;
					onLongPress(b);
				}
			}
			if (!down && buttonHeld[b] && !holdFired[b])
				onShortPress(b);
			buttonHeld[b] = down;
		}
	}

	void process(const ProcessArgs& args) override {
		if (waveKnobs) {
			for (int c = 0; c < NUM_CHANNELS; c++)
				wave[c] = clamp((int) std::round(params[WAVE_PARAM + c].getValue()), 0, NUM_WAVES - 1);
		}
		else
			processButtons(args.sampleTime);

		bool seqPlaying[NUM_CHANNELS];
		bool gateOn[NUM_CHANNELS];
		float pitch[NUM_CHANNELS];
		float pwmCv[NUM_CHANNELS];

		for (int c = 0; c < NUM_CHANNELS; c++) {
			// Gate: a binary VCA, or the sequencer clock.
			int gateIn = normalledInput(GATE_INPUT, c);
			bool clocked = false;
			if (gateIn >= 0) {
				clocked = gateTrigger[c].process(inputs[gateIn].getVoltage(), GATE_LOW, GATE_HIGH);
			}
			seqPlaying[c] = seqOn[c] && seqLen[c] > 0 && !(mode == MODE_RECORD && selected == c);
			if (seqPlaying[c]) {
				if (clocked)
					seqStep[c] = (seqStep[c] + 1) % seqLen[c];
				if (seqStep[c] >= seqLen[c])
					seqStep[c] = 0;
				gateOn[c] = true;
			}
			else {
				gateOn[c] = gateIn < 0 || gateTrigger[c].isHigh();
			}

			float p = currentKnobPitch(c);
			if (seqPlaying[c])
				p += seq[c][seqStep[c]];
			if (quantize[c])
				p = std::round(p * 12.f) / 12.f;

			// MOD: FM, or the pulse width in PWM mode on channels 1-3.
			float mod = inputs[MOD_INPUT + c].getVoltage();
			pwmCv[c] = 0.f;
			if (c < 3 && wave[c] == PWM_WAVE)
				pwmCv[c] = mod;
			else
				p += mod;
			pitch[c] = p;
		}

		float maxFreq = args.sampleRate * 0.45f;
		float out[NUM_CHANNELS];
		for (int c = 0; c < NUM_CHANNELS; c++) {
			float freq = clamp(dsp::FREQ_C4 * dsp::exp2_taylor5(clamp(pitch[c], -8.f, 8.f)), 1.f, maxFreq);
			float dt = freq * args.sampleTime;
			if (c < 3) {
				pulse[c].pendingWidth = wave[c] == PWM_WAVE ? pwmWidth(pwmCv[c]) : PULSE_WIDTHS[wave[c]];
				pulse[c].pendingGate = gateOn[c];
				// Sync: Edges restarts channel 2's timer from an interrupt on channel 1's timer
				// reaching TOP, halfway through channel 1's cycle.
				float syncTau = -1.f;
				if (c == 1 && params[SYNC12_PARAM].getValue() > 0.f)
					syncTau = pulse[0].topTau;
				out[c] = pulse[c].process(dt, syncTau);
			}
			else {
				// As on Edges, a closed gate outputs mid-scale (0 V) at once and freezes the
				// oscillator, which picks up where it stopped when the gate opens.
				out[c] = gateOn[c] ? osc4.process(dt, wave[c]) : 0.f;
			}
		}

		// Ring modulation: Edges XORs the timer outputs. With high = +1 and low = -1, XOR is minus
		// the product. A closed gate holds a channel low, so with channel 1's gate closed channel 2
		// or 3 passes through unchanged, and with channel 2's closed, channel 1 comes through.
		if (params[RING12_PARAM].getValue() > 0.f)
			out[1] = -out[0] * out[1];
		if (params[RING13_PARAM].getValue() > 0.f)
			out[2] = -out[0] * out[2];

		float mix = 0.f;
		for (int c = 0; c < NUM_CHANNELS; c++) {
			// Every Edges output is AC-coupled through 10 uF into 10k: a 1.6 Hz high-pass.
			outputCoupling[c].process(OUT_VOLTS * out[c]);
			float v = outputCoupling[c].highpass();
			outputs[OUT_OUTPUT + c].setVoltage(v);
			if (!outputs[OUT_OUTPUT + c].isConnected())
				mix += params[LEVEL_PARAM + c].getValue() * v;
		}
		outputs[MIX_OUTPUT].setVoltage(0.5f * mix);

		blinkPhase += args.sampleTime * 4.f;
		if (blinkPhase >= 1.f)
			blinkPhase -= 1.f;
		if (lightDivider.process())
			updateLights(gateOn, seqPlaying);
	}

	void updateLights(const bool* gateOn, const bool* seqPlaying) {
		float led[NUM_CHANNELS] = {};
		bool blink = blinkPhase < 0.5f;
		if (mode == MODE_SETTINGS) {
			led[0] = quantize[selected];
			led[1] = seqOn[selected];
			led[2] = blink;
			led[3] = blink;
		}
		else if (mode == MODE_RECORD) {
			led[recStep % 4] = 1.f;
		}
		else {
			for (int c = 0; c < NUM_CHANNELS; c++) {
				int gateIn = normalledInput(GATE_INPUT, c);
				led[c] = seqPlaying[c] ? (gateIn >= 0 && gateTrigger[c].isHigh()) : gateOn[c];
			}
		}
		for (int c = 0; c < NUM_CHANNELS; c++)
			lights[CHANNEL_LIGHT + c].setBrightness(led[c]);
	}

	json_t* dataToJson() override {
		json_t* root = json_object();
		json_t* chans = json_array();
		for (int c = 0; c < NUM_CHANNELS; c++) {
			json_t* ch = json_object();
			json_object_set_new(ch, "wave", json_integer(wave[c]));
			json_object_set_new(ch, "quantize", json_boolean(quantize[c]));
			json_object_set_new(ch, "sequencer", json_boolean(seqOn[c]));
			json_t* steps = json_array();
			for (int s = 0; s < seqLen[c]; s++)
				json_array_append_new(steps, json_real(seq[c][s]));
			json_object_set_new(ch, "sequence", steps);
			json_array_append_new(chans, ch);
		}
		json_object_set_new(root, "channels", chans);
		return root;
	}

	void dataFromJson(json_t* root) override {
		json_t* chans = json_object_get(root, "channels");
		if (!chans)
			return;
		for (int c = 0; c < NUM_CHANNELS && c < (int) json_array_size(chans); c++) {
			json_t* ch = json_array_get(chans, c);
			if (json_t* j = json_object_get(ch, "wave"))
				wave[c] = clamp((int) json_integer_value(j), 0, NUM_WAVES - 1);
			if (json_t* j = json_object_get(ch, "quantize"))
				quantize[c] = json_boolean_value(j);
			if (json_t* j = json_object_get(ch, "sequencer"))
				seqOn[c] = json_boolean_value(j) && !waveKnobs;
			if (json_t* steps = json_object_get(ch, "sequence")) {
				seqLen[c] = std::min((int) json_array_size(steps), MAX_STEPS);
				for (int s = 0; s < seqLen[c]; s++)
					seq[c][s] = json_number_value(json_array_get(steps, s));
			}
			seqStep[c] = 0;
		}
	}
};


/** The four waveform readouts, one under each WAVEFORM SELECT button: each shows its channel's
waveform, or what the channel is doing in settings and record mode. They are one widget so the
MetaModule lists a single display instead of four. */
struct WaveDisplay : TransparentWidget {
	EvansHowl* module;
	/** Centre of each readout, in mm, and the size of one readout. */
	const float* xMm;
	float yMm;
	Vec cellMm = Vec(13.5f, 4.6f);

	WaveDisplay(const float* xMm, float yMm, EvansHowl* module) {
		this->module = module;
		this->xMm = xMm;
		this->yMm = yMm;
		Vec topLeft = mm2px(Vec(xMm[0] - cellMm.x / 2, yMm - cellMm.y / 2));
		Vec bottomRight = mm2px(Vec(xMm[NUM_CHANNELS - 1] + cellMm.x / 2, yMm + cellMm.y / 2));
		box.pos = topLeft;
		box.size = bottomRight.minus(topLeft);
	}

	void draw(const DrawArgs& args) override {
		std::shared_ptr<window::Font> font = loadPanelFont();
		if (!font || font->handle < 0)
			return;
		Vec cell = mm2px(cellMm);
		for (int channel = 0; channel < NUM_CHANNELS; channel++) {
			std::string text;
			bool highlight = false;
			int wave = module ? module->wave[channel] : 0;
			text = channel < 3 ? PULSE_NAMES[wave] : WAVE4_NAMES[wave];
			if (module && module->mode != EvansHowl::MODE_PLAY && module->selected == channel) {
				highlight = true;
				text = module->mode == EvansHowl::MODE_SETTINGS ? "SETTINGS" : string::f("REC %d", module->recStep + 1);
			}
			else if (module && module->seqOn[channel] && module->seqLen[channel] > 0) {
				text += string::f(" %d/%d", module->seqStep[channel] + 1, module->seqLen[channel]);
			}

			float x = mm2px(xMm[channel] - xMm[0]);
			nvgBeginPath(args.vg);
			nvgRoundedRect(args.vg, x, 0, cell.x, cell.y, 2.f);
			nvgFillColor(args.vg, highlight ? COLOR_LIT_DARK : nvgRGB(0x26, 0x26, 0x26));
			nvgFill(args.vg);
			nvgFontFaceId(args.vg, font->handle);
			nvgFontSize(args.vg, 9.f);
			nvgFillColor(args.vg, COLOR_CREAM);
			nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			nvgText(args.vg, x + cell.x / 2, cell.y / 2, text.c_str(), NULL);
		}
	}
};


struct EvansHowlWidget : ModuleWidget {
	void label(float xMm, float yMm, std::string text, float size = LABEL_SIZE) {
		addPanelArt(this, new PanelLabel(Vec(xMm, yMm), text, size));
	}

	EvansHowlWidget(EvansHowl* module, bool waveKnobs = false) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/EvansHowl.svg")));
		addScrews(this);

		label(50.8f, 6.f, "EVAN'S HOWL", TITLE_SIZE);

		// Laid out like the Edges panel: one row per channel, with the XMOD toggles between FREQ and
		// OUT, LEVEL right of OUT, and the four WAVEFORM SELECT buttons in a row along the bottom.
		const float xGate = 11.f, xVoct = 22.f, xMod = 33.f, xFreq = 46.f, xXmod = 56.5f, xOut = 75.f, xLevel = 90.f;
		const float headerY = 16.f;
		label(xGate, headerY, "GATE");
		label(xVoct, headerY, "V/OCT");
		label(xMod, headerY, "MOD");
		label(xFreq, headerY, "FREQ");
		label(xXmod + 3.f, headerY, "XMOD");
		label(xOut, headerY, "OUT");
		label(xLevel, headerY, "LEVEL");

		const float rowY[NUM_CHANNELS] = {27.f, 45.f, 63.f, 81.f};
		for (int c = 0; c < NUM_CHANNELS; c++) {
			float y = rowY[c];
			label(4.5f, y, string::f("%d", c + 1), TITLE_SIZE);
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(xGate, y)), module, EvansHowl::GATE_INPUT + c));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(xVoct, y)), module, EvansHowl::VOCT_INPUT + c));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(xMod, y)), module, EvansHowl::MOD_INPUT + c));
			addParam(createParamCentered<MediumKnob>(mm2px(Vec(xFreq, y)), module, EvansHowl::FREQ_PARAM + c));
			addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(xOut, y)), module, EvansHowl::OUT_OUTPUT + c));
			addParam(createParamCentered<MediumKnob>(mm2px(Vec(xLevel, y)), module, EvansHowl::LEVEL_PARAM + c));
		}

		// XMOD: a vertical toggle on each of rows 1-3, up for on. On the MetaModule they are two-position
		// knobs instead, which are easier to map and turn there than switches; 56 mm clears FREQ.
		const char* xmodTop[3] = {"SYNC", "RING", "RING"};
		const char* xmodBottom[3] = {"1>2", "1>2", "1>3"};
		for (int i = 0; i < 3; i++) {
#ifdef METAMODULE
			addParam(createParamCentered<SmallKnob>(mm2px(Vec(56.f, rowY[i])), module, EvansHowl::SYNC12_PARAM + i));
#else
			addParam(createParamCentered<CKSS>(mm2px(Vec(xXmod, rowY[i])), module, EvansHowl::SYNC12_PARAM + i));
#endif
			// Far enough right to clear the knobs on the MetaModule.
			label(xXmod + 7.5f, rowY[i] - 1.8f, xmodTop[i], 7.5f);
			label(xXmod + 7.5f, rowY[i] + 1.8f, xmodBottom[i], 7.5f);
		}

		// WAVEFORM SELECT: four buttons in a row, each with its LED above and its waveform below. The
		// knob version has a waveform knob in place of each button.
		label(34.5f, 95.f, "WAVEFORM SELECT");
		static const float xButton[NUM_CHANNELS] = {12.f, 27.f, 42.f, 57.f};
		for (int c = 0; c < NUM_CHANNELS; c++) {
			addChild(createLightCentered<SmallLight<SeafoamLight>>(mm2px(Vec(xButton[c], 100.f)), module, EvansHowl::CHANNEL_LIGHT + c));
			Vec pos = mm2px(Vec(xButton[c], 106.5f));
			if (waveKnobs)
				addParam(createParamCentered<SmallKnob>(pos, module, EvansHowl::WAVE_PARAM + c));
			else
				addParam(createParamCentered<VCVButton>(pos, module, EvansHowl::WAVE_PARAM + c));
		}
		addChild(new WaveDisplay(xButton, 114.f, module));

		label(82.5f, 96.f, "MIX");
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(82.5f, 105.f)), module, EvansHowl::MIX_OUTPUT));
#ifndef METAMODULE
		stripForPanelBaking(this);
#endif
	}

	void appendContextMenu(Menu* menu) override {
		EvansHowl* module = getModule<EvansHowl>();
		menu->addChild(new MenuSeparator);
		for (int c = 0; c < NUM_CHANNELS; c++) {
			menu->addChild(createSubmenuItem(string::f("Channel %d", c + 1), "", [=](Menu* menu) {
				// The knob version sets the waveform with its knobs and has no sequencer.
				if (!module->waveKnobs) {
					std::vector<std::string> names;
					for (int w = 0; w < NUM_WAVES; w++)
						names.push_back(c < 3 ? PULSE_NAMES[w] : WAVE4_MENU_NAMES[w]);
					menu->addChild(createIndexSubmenuItem("Waveform", names,
						[=]() { return module->wave[c]; },
						[=](size_t w) { module->wave[c] = w; }));
				}
				menu->addChild(createBoolPtrMenuItem("Quantize to semitones", "", &module->quantize[c]));
				if (!module->waveKnobs) {
					menu->addChild(createBoolMenuItem("Sequencer", "",
						[=]() { return module->seqOn[c]; },
						[=](bool on) { module->seqOn[c] = on; module->seqStep[c] = 0; }));
					menu->addChild(createMenuItem("Clear sequence", string::f("%d steps", module->seqLen[c]),
						[=]() { module->clearSequence(c); }));
				}
			}));
		}
	}
};


Model* modelEvansHowl = createModel<EvansHowl, EvansHowlWidget>("EvansHowl");


#ifdef METAMODULE
/** MetaModule only: Evan's Howl for players without the button expander. Each WAVEFORM SELECT
button is a knob, and there is no settings mode or sequencer. It uses the same faceplate. */
struct EvansHowlKnobs : EvansHowl {
	EvansHowlKnobs() : EvansHowl(true) {}
};

struct EvansHowlKnobsWidget : EvansHowlWidget {
	EvansHowlKnobsWidget(EvansHowlKnobs* module) : EvansHowlWidget(module, true) {}
};

Model* modelEvansHowlKnobs = createModel<EvansHowlKnobs, EvansHowlKnobsWidget>("EvansHowlKnobs");
#endif
