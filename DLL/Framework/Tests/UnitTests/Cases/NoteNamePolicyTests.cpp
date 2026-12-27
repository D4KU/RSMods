#include "NoteNamePolicy.hpp"

#include <string>

using NoteNamePolicy::Tuning;

namespace {
	constexpr Tuning kStandard{};
	constexpr Tuning kDropD{ 254, 0, 0, 0, 0, 0 };
	constexpr Tuning kEbStandard{ 255, 255, 255, 255, 255, 255 };

	std::string Name(int string, int fret, const Tuning& tuning) {
		const auto pitchClass = NoteNamePolicy::PitchClass(string, fret, tuning);
		return pitchClass ? NoteNamePolicy::kNames[*pitchClass] : "";
	}
}

TEST(NoteNamePolicy, NamesOpenStrings) {
	const std::string expected[] = { "E", "A", "D", "G", "B", "E" };
	for (int string = 0; string < NoteNamePolicy::kStrings; string++)
		EXPECT_EQ(Name(string, 0, kStandard), expected[string]);
}

TEST(NoteNamePolicy, UsesSharps) {
	EXPECT_EQ(Name(1, 1, kStandard), "A#");
	EXPECT_EQ(Name(0, 2, kStandard), "F#");
	EXPECT_EQ(Name(4, 4, kStandard), "D#");
}

TEST(NoteNamePolicy, FollowsTheTuning) {
	EXPECT_EQ(Name(0, 0, kDropD), "D");
	EXPECT_EQ(Name(1, 0, kDropD), "A");
	EXPECT_EQ(Name(5, 0, kEbStandard), "D#");
	EXPECT_EQ(Name(0, 1, kEbStandard), "E");
}

TEST(NoteNamePolicy, RepeatsAfterAnOctave) {
	for (int string = 0; string < NoteNamePolicy::kStrings; string++)
		EXPECT_EQ(Name(string, 0, kDropD), Name(string, 12, kDropD));
}

TEST(NoteNamePolicy, StaysInRangeForVeryLowTunings) {
	constexpr Tuning low{ 0x80, 0, 0, 0, 0, 0 };
	EXPECT_EQ(Name(0, 0, low), "G#");
}

TEST(NoteNamePolicy, RejectsImpossiblePositions) {
	EXPECT_EQ(Name(-1, 0, kStandard), "");
	EXPECT_EQ(Name(6, 0, kStandard), "");
	EXPECT_EQ(Name(0, -1, kStandard), "");
	EXPECT_EQ(Name(0, 25, kStandard), "");
}

TEST(NoteNamePolicy, PacksEveryTuning) {
	for (const Tuning& tuning : { kStandard, kDropD, kEbStandard })
		EXPECT_EQ(NoteNamePolicy::Unpack(NoteNamePolicy::Pack(tuning)), tuning);

	EXPECT_FALSE(NoteNamePolicy::Unpack(NoteNamePolicy::kUnknownTuning));
}
