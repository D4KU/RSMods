#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

#include "../Framework/Framework.hpp"
#include "../NoteNamePolicy.hpp"

/// <summary>
/// Shows the name of a note (C, F#, ...) in place of the yellow fret number under it on the highway.
///
/// The game draws gems and numbers as hardware instances, so each draw's instance buffer tells where they are.
/// A number is hidden once the gems it belongs to are known, and the name is drawn at its place at the end of the
/// frame. A number without a known gem stays as it is.
///
/// Everything except the settings, the key and the tuning runs on the render thread.
/// </summary>
class NoteNamesMod final : public Framework::IMod {
public:
	MOD_ID(NoteNamesMod)
	Framework::SettingDefs Settings() const override;
	void OnInitialize(Framework::ModContext& c) override;
	void OnSettingsChanged(Framework::ModContext& c) override;
	void OnSongTick(Framework::ModContext& c) override;
	void OnSongExit(Framework::ModContext& c) override;
	void OnShutdown(Framework::ModContext& c) override;

	// First three rows of an instance's world matrix. World X runs along the highway with the strings at 0,
	// Y across the frets and Z up.
	struct Instance {
		float world[3][4];

		float X() const { return world[0][3]; }
		float Y() const { return world[1][3]; }
		float Z() const { return world[2][3]; }
	};

	struct Gem {
		float x;
		float z;
		int string;
		int fret;
	};

	struct Label {
		float x;
		float y;
		float z;
		float scale;
		int string;
		int fret;
	};

private:
	Framework::DrawResult OnDraw(Framework::DrawContext& ctx);
	void OnShaderConstants(const Framework::DeviceEvent::VertexShaderConstants& e);
	void OnFrame();

	void ReadFretWires(IDirect3DDevice9* device);
	void CollectGems(IDirect3DDevice9* device, bool openString);
	void CollectStems(IDirect3DDevice9* device);
	bool ReplaceDigits(IDirect3DDevice9* device);
	bool AddLabels(const Instance& digit);
	void AddLabel(const Label& label);

	int FretAt(float y) const;
	int StringOf(float colorCoordinate, float height);
	std::vector<Gem> ChordAt(float x) const;
	std::vector<Gem> ChordBefore(float x) const;
	void FollowChords();

	void CreateAtlas(IDirect3DDevice9* device);
	void ReleaseAtlas();
	void DrawLabels();

	// Written on MainThread, read on the render thread.
	std::atomic<bool> on_{ false };
	std::atomic<std::uint64_t> packedTuning_{ NoteNamePolicy::kUnknownTuning };

	// MainThread: the setting's last value, so only a change of it overrides the key.
	bool settingOn_ = false;

	// This frame.
	NoteNamePolicy::Tuning tuning_{};
	std::vector<Gem> gems_;
	std::vector<Gem> stems_;
	std::vector<Label> labels_;
	std::vector<Label> pendingLabels_;
	std::vector<Instance> instances_;
	std::vector<float> colors_;

	// The first vertex shader constants hold the camera's view-projection matrix, as rows.
	std::array<std::array<float, 4>, 4> shaderConstants_{};
	std::array<std::array<float, 4>, 4> viewProjection_{};

	// A repeated chord is drawn without gems, so its notes come from the chord before it.
	std::vector<Gem> playedChord_;
	std::vector<Gem> nextChord_;
	float lastSongTime_ = 0.f;

	std::array<float, NoteNamePolicy::kStrings> stringHeight_{};
	std::array<bool, NoteNamePolicy::kStrings> stringHeightKnown_{};

	// Used until the game draws the real ones.
	std::array<float, NoteNamePolicy::kFrets + 1> fretWires_{
		-53.6527f, -47.2859f, -41.5713f, -35.9062f, -30.4194f, -25.0899f, -20.0144f, -14.9412f, -10.0836f, -5.36222f,
		-0.759047f, 3.75125f, 8.11237f, 12.3726f, 16.5238f, 20.6624f, 24.5914f, 28.5391f, 32.3165f, 36.1167f, 39.779f,
		43.3392f, 46.78f, 50.2136f, 53.6527f
	};

	IDirect3DTexture9* atlas_ = nullptr;
};
