#pragma once

#include <array>
#include <cstdint>
#include <optional>

// Which name belongs to a string and fret. Free of game and Direct3D types, so it can be tested on its own.
namespace NoteNamePolicy {
	inline constexpr int kStrings = 6;
	inline constexpr int kFrets = 24;

	// Index is the pitch class.
	inline constexpr std::array<const char*, 12> kNames{ "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

	// Open strings in standard tuning as MIDI notes, low string first. A bass has the same pitch classes on its four.
	inline constexpr std::array<int, kStrings> kOpenNotes{ 40, 45, 50, 55, 59, 64 };

	// One byte per string, low string first, in semitones from E standard: -2 (D standard) is 254.
	using Tuning = std::array<std::uint8_t, kStrings>;

	// Index into kNames, or nullopt for a string or fret that can't exist.
	constexpr std::optional<int> PitchClass(int string, int fret, const Tuning& tuning) {
		const bool exists = string >= 0 && string < kStrings && fret >= 0 && fret <= kFrets;
		if (!exists)
			return std::nullopt;

		const int pitch = kOpenNotes[string] + static_cast<std::int8_t>(tuning[string]) + fret;
		return (pitch % 12 + 12) % 12;
	}

	// A tuning in one word, so one thread can hand it to another. Zero means it isn't known yet.
	inline constexpr std::uint64_t kUnknownTuning = 0;

	constexpr std::uint64_t Pack(const Tuning& tuning) {
		std::uint64_t packed = 1;
		for (const std::uint8_t string : tuning)
			packed = packed << 8 | string;

		return packed;
	}

	constexpr std::optional<Tuning> Unpack(std::uint64_t packed) {
		if (packed == kUnknownTuning)
			return std::nullopt;

		Tuning tuning{};
		for (int string = kStrings - 1; string >= 0; string--) {
			tuning[string] = static_cast<std::uint8_t>(packed & 0xFF);
			packed >>= 8;
		}

		return tuning;
	}
}
