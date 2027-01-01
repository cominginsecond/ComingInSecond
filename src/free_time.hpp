// Lengths for Longhand and Shorthand with SYNC off, where there are no beats, only time.
#pragma once
#include <rack.hpp>


/** With SYNC off, time is counted in units of half a second. Shapes are stored per unit, just as they are
stored per beat with SYNC on. */
static const double SECONDS_PER_UNIT = 0.5;
static const double MIN_FREE_SECONDS = 0.1;
static const double MAX_FREE_SECONDS = 300.0;
static const int MAX_UNITS = (int) (MAX_FREE_SECONDS / SECONDS_PER_UNIT);
/** LENGTH knobs go from 0 to 8. Up to here, they are all the way down, and there is no length set. */
static const float NO_LENGTH_KNOB = 0.04f;
static const float FULL_LENGTH_KNOB = 8.f;
/** How long the warning before SYNC clears a recording stays up. */
static const float SYNC_WARNING_SECONDS = 5.f;


/** To whole milliseconds, which is what the screens show. */
inline double roundUnits(double units) {
	double ms = std::round(units * SECONDS_PER_UNIT * 1000.0);
	ms = std::max(MIN_FREE_SECONDS * 1000.0, std::min(ms, MAX_FREE_SECONDS * 1000.0));
	return ms / 1000.0 / SECONDS_PER_UNIT;
}

/** LENGTH knob position to units, or 0 when it is all the way down. */
inline double knobToUnits(float x) {
	if (x <= NO_LENGTH_KNOB)
		return 0.0;
	double p = ((double) x - NO_LENGTH_KNOB) / (FULL_LENGTH_KNOB - NO_LENGTH_KNOB);
	return roundUnits(MIN_FREE_SECONDS * std::pow(MAX_FREE_SECONDS / MIN_FREE_SECONDS, p) / SECONDS_PER_UNIT);
}

/** The knob position for a length, which is never all the way down. */
inline float unitsToKnob(double units) {
	double p = std::log(units * SECONDS_PER_UNIT / MIN_FREE_SECONDS) / std::log(MAX_FREE_SECONDS / MIN_FREE_SECONDS);
	return rack::math::clamp((float) (NO_LENGTH_KNOB + p * (FULL_LENGTH_KNOB - NO_LENGTH_KNOB)), NO_LENGTH_KNOB + 1e-4f, FULL_LENGTH_KNOB);
}

/** Minutes, seconds and milliseconds: 1:23.456 */
inline std::string timeText(double units) {
	int ms = (int) std::round(units * SECONDS_PER_UNIT * 1000.0);
	return rack::string::f("%d:%02d.%03d", ms / 60000, ms / 1000 % 60, ms % 1000);
}

/** Reads 1:23.456, 83.4, 500 ms or 2 min, and gives units. */
inline double unitsFromText(const std::string& s) {
	double v = std::atof(s.c_str());
	size_t colon = s.find(':');
	if (colon != std::string::npos)
		v = v * 60.0 + std::atof(s.c_str() + colon + 1);
	else if (s.find("ms") != std::string::npos)
		v /= 1000.0;
	else if (s.find("min") != std::string::npos)
		v *= 60.0;
	return v / SECONDS_PER_UNIT;
}

/** Cycle lengths for the standard shapes with SYNC off, in units. */
static const std::vector<std::pair<std::string, double>> FREE_CYCLES = {
	{"0.1 seconds", 0.2}, {"0.25 seconds", 0.5}, {"0.5 seconds", 1}, {"1 second", 2}, {"2 seconds", 4},
	{"5 seconds", 10}, {"10 seconds", 20}, {"30 seconds", 60}, {"1 minute", 120}, {"5 minutes", 600},
};
