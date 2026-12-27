#include "../stdafx.h"
#include "NoteNamesMod.hpp"

#include "../D3D/D3D.hpp"
#include "../GameState.hpp"
#include "../SongSession.hpp"
#include "../SongTuning.hpp"

#include <algorithm>
#include <cmath>

using Framework::Availability;
using Framework::DrawContext;
using Framework::DrawOutcome;
using Framework::DrawPath;
using Framework::DrawResult;
using Framework::KeyEdge;
using Framework::KeyEvent;
using Framework::ModContext;
using Framework::SettingDef;
using Framework::SettingDefs;

namespace {
	constexpr char kEnabled[] = "ShowNoteNames";
	constexpr char kToggleKey[] = "ShowNoteNamesKey";

	constexpr UINT kMaxInstances = 256;
	constexpr size_t kMaxGems = 512;

	// Vertex elements of every highway draw this mod looks at.
	constexpr UINT kHighwayElements = 7;

	// Two things closer together than this along the highway are played at the same time.
	constexpr float kSameTime = 0.5f;

	// The numbers under notes use this color coordinate; the lane markers (3, 5, 7, ...) use 1/2 and 5/6.
	constexpr float kNoteDigitColor = 1.f / 6.f;

	// Names in the atlas: 4 columns, 3 rows.
	constexpr int kColumns = 4;
	constexpr int kCellWidth = 128;
	constexpr int kCellHeight = 96;
	constexpr int kAtlasSize = 512;
	constexpr int kFontHeight = 76;
	constexpr int kOutline = 2;

	// Size of a cell in world units, which makes the letters as high as the game's digits.
	constexpr float kLabelHeight = 3.6f;
	constexpr float kLabelWidth = kLabelHeight * kCellWidth / kCellHeight;
	constexpr float kStackedScale = 0.7f;

	// Gems fade in at the far end of the highway, and their names with them.
	constexpr float kFadeStart = -345.f;
	constexpr float kFadeEnd = -305.f;

	// A chord this close to the strings counts as played once it's gone.
	constexpr float kNearStrings = -60.f;

	/// Row of the game's color ramp: 0-5 are the strings, 6-7 deactivated notes, 8-15 the same for colorblind mode.
	/// Notes have no color yet in the frame they appear in, which gives -1.
	int ColorRow(float colorCoordinate) {
		const int row = static_cast<int>(std::floor(colorCoordinate * 16.f));
		return colorCoordinate > 0.f && row < 16 ? row : -1;
	}

	bool AtSameTime(float a, float b) {
		return std::fabs(a - b) < kSameTime;
	}

	/// Reads the start of every instance of the current draw. The game refills these buffers from the CPU each frame.
	template <typename T>
	bool ReadInstances(IDirect3DDevice9* device, UINT stream, std::vector<T>& result) {
		result.clear();

		UINT frequency = 0;
		const bool instanced = SUCCEEDED(device->GetStreamSourceFreq(0, &frequency)) && (frequency & D3DSTREAMSOURCE_INDEXEDDATA);
		const UINT count = (std::min)(static_cast<UINT>(frequency & 0x3FFFFFFF), kMaxInstances);
		if (!instanced || count == 0)
			return false;

		IDirect3DVertexBuffer9* buffer = nullptr;
		UINT offset = 0;
		UINT stride = 0;
		if (FAILED(device->GetStreamSource(stream, &buffer, &offset, &stride)) || !buffer)
			return false;

		D3DVERTEXBUFFER_DESC description{};
		const bool inside = SUCCEEDED(buffer->GetDesc(&description)) && offset + count * stride <= description.Size;

		void* data = nullptr;
		const bool readable = stride >= sizeof(T) && inside;
		if (readable && SUCCEEDED(buffer->Lock(offset, count * stride, &data, D3DLOCK_NOOVERWRITE | D3DLOCK_NOSYSLOCK))) {
			result.resize(count);
			for (UINT i = 0; i < count; i++)
				memcpy(&result[i], static_cast<const BYTE*>(data) + i * stride, sizeof(T));

			buffer->Unlock();
		}

		buffer->Release();
		return !result.empty();
	}

	/// Makes instances of the current draw invisible by giving them no size.
	bool HideInstances(IDirect3DDevice9* device, UINT stream, const std::vector<UINT>& hidden) {
		IDirect3DVertexBuffer9* buffer = nullptr;
		UINT offset = 0;
		UINT stride = 0;
		if (FAILED(device->GetStreamSource(stream, &buffer, &offset, &stride)) || !buffer)
			return false;

		bool done = true;
		for (const UINT i : hidden) {
			void* data = nullptr;
			if (FAILED(buffer->Lock(offset + i * stride, stride, &data, D3DLOCK_NOOVERWRITE | D3DLOCK_NOSYSLOCK))) {
				done = false;
				break;
			}

			memset(data, 0, sizeof(NoteNamesMod::Instance));
			buffer->Unlock();
		}

		buffer->Release();
		return done;
	}

	/// The quads on the highway are told apart by the size of their texture.
	bool HasTexture(IDirect3DDevice9* device, UINT width, UINT height) {
		IDirect3DBaseTexture9* texture = nullptr;
		if (FAILED(device->GetTexture(0, &texture)) || !texture)
			return false;

		D3DSURFACE_DESC description{};
		if (texture->GetType() == D3DRTYPE_TEXTURE)
			static_cast<IDirect3DTexture9*>(texture)->GetLevelDesc(0, &description);

		texture->Release();
		return description.Width == width && description.Height == height;
	}

	bool IsOpenStringGem(const Mesh& mesh) {
		return mesh == Mesh{ 36, 40, 50 };
	}

	bool IsFrettedGem(const Mesh& mesh) {
		const bool normal = mesh == Mesh{ 36, 40, 76 };
		const bool hammerOnOrHarmonic = mesh == Mesh{ 36, 40, 78 };
		const bool tap = mesh == Mesh{ 36, 44, 92 };
		const bool pinchHarmonic = mesh == Mesh{ 36, 450, 482 };
		return normal || hammerOnOrHarmonic || tap || pinchHarmonic;
	}

	/// White names on black, one per cell. Returns the pixels row by row, or nothing if GDI fails.
	std::vector<DWORD> RenderNames() {
		BITMAPINFO info{};
		info.bmiHeader.biSize = sizeof(info.bmiHeader);
		info.bmiHeader.biWidth = kAtlasSize;
		info.bmiHeader.biHeight = -kAtlasSize;
		info.bmiHeader.biPlanes = 1;
		info.bmiHeader.biBitCount = 32;

		const HDC dc = CreateCompatibleDC(nullptr);
		if (!dc)
			return {};

		void* bits = nullptr;
		const HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
		if (!bitmap || !bits) {
			DeleteDC(dc);
			return {};
		}

		const HFONT font = CreateFontA(-kFontHeight, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
			CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Trebuchet MS");
		const HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
		const HGDIOBJ oldFont = SelectObject(dc, font);
		SetBkMode(dc, TRANSPARENT);
		SetTextColor(dc, RGB(255, 255, 255));

		for (int i = 0; i < static_cast<int>(NoteNamePolicy::kNames.size()); i++) {
			const int left = i % kColumns * kCellWidth;
			const int top = i / kColumns * kCellHeight;
			RECT cell{ left, top, left + kCellWidth, top + kCellHeight };
			DrawTextA(dc, NoteNamePolicy::kNames[i], -1, &cell, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
		}

		GdiFlush();
		const DWORD* first = static_cast<const DWORD*>(bits);
		std::vector<DWORD> pixels(first, first + kAtlasSize * kAtlasSize);

		SelectObject(dc, oldBitmap);
		SelectObject(dc, oldFont);
		DeleteObject(font);
		DeleteObject(bitmap);
		DeleteDC(dc);
		return pixels;
	}

	/// Brightest pixel within the outline's reach, which is how opaque the dark edge is there.
	int OutlineAt(const std::vector<DWORD>& pixels, int x, int y) {
		int brightest = 0;
		for (int dy = -kOutline; dy <= kOutline; dy++) {
			for (int dx = -kOutline; dx <= kOutline; dx++) {
				const bool inReach = dx * dx + dy * dy <= kOutline * kOutline;
				const bool inAtlas = x + dx >= 0 && x + dx < kAtlasSize && y + dy >= 0 && y + dy < kAtlasSize;
				if (inReach && inAtlas)
					brightest = (std::max)(brightest, static_cast<int>(pixels[(y + dy) * kAtlasSize + x + dx] & 0xFF));
			}
		}

		return brightest;
	}

	void EnableMipmaps(const ImDrawList*, const ImDrawCmd* command) {
		const auto device = static_cast<IDirect3DDevice9*>(command->UserCallbackData);
		device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
	}
}

// ---- Settings, key and tuning (MainThread) ---------------------------------------------------------

SettingDefs NoteNamesMod::Settings() const {
	return {
		SettingDef::Toggle(kEnabled, "Show Note Names")
			.Hint("Shows the name of the note (C, F#, ...) instead of the fret number under it, for the song's tuning.")
			.Heading(Framework::SettingHeading::HighwayAndScenery),
		Framework::KeyBind(kToggleKey, "Show Note Names", "VK_F8"),
	};
}

void NoteNamesMod::OnInitialize(ModContext& c) {
	settingOn_ = c.IsOn(kEnabled);
	on_.store(settingOn_, std::memory_order_relaxed);

	c.Commands().BindSetting(kToggleKey, KeyEdge::Up, Availability::Active, [this](ModContext&, const KeyEvent&) {
		on_.store(!on_.load(std::memory_order_relaxed), std::memory_order_relaxed);
	}, {}, "Show Note Names");

	c.Draw().Register("NoteNames", 0, DrawPath::Indexed, [this](DrawContext& ctx) {
		return OnDraw(ctx);
	});

	c.Draw().OnVertexShaderConstants([this](Framework::DeviceEvent::VertexShaderConstants& e) {
		OnShaderConstants(e);
	});

	c.Draw().RegisterFrame([this](IDirect3DDevice9* device) {
		if (on_.load(std::memory_order_relaxed))
			CreateAtlas(device);
	});

	c.Draw().RegisterTextureLifecycle([this](IDirect3DDevice9* device) { CreateAtlas(device); }, [this] { ReleaseAtlas(); });

	c.Menu().RegisterOverlay("note-names", 0, [this] {
		OnFrame();
	});
}

void NoteNamesMod::OnSettingsChanged(ModContext& c) {
	const bool settingOn = c.IsOn(kEnabled);
	if (settingOn == settingOn_)
		return;

	settingOn_ = settingOn;
	on_.store(settingOn, std::memory_order_relaxed);
}

void NoteNamesMod::OnSongTick(ModContext&) {
	// Two players can have different tunings, and the highway draws don't tell whose they are.
	const auto tuning = GameState::IsMultiplayer() ? std::nullopt : SongTuning::GetCurrentTuning();
	packedTuning_.store(tuning ? NoteNamePolicy::Pack(*tuning) : NoteNamePolicy::kUnknownTuning, std::memory_order_relaxed);
}

void NoteNamesMod::OnSongExit(ModContext&) {
	packedTuning_.store(NoteNamePolicy::kUnknownTuning, std::memory_order_relaxed);
}

void NoteNamesMod::OnShutdown(ModContext& c) {
	c.Draw().RequestTextureRelease();
}

// ---- The game's draws (render thread) --------------------------------------------------------------

void NoteNamesMod::OnShaderConstants(const Framework::DeviceEvent::VertexShaderConstants& e) {
	if (!e.data || e.startRegister >= shaderConstants_.size())
		return;

	const UINT room = static_cast<UINT>(shaderConstants_.size()) - e.startRegister;
	const UINT count = (std::min)(e.vector4fCount, room);
	memcpy(&shaderConstants_[e.startRegister], e.data, count * sizeof(shaderConstants_[0]));
}

DrawResult NoteNamesMod::OnDraw(DrawContext& ctx) {
	const bool highwayDraw = ctx.thicc.NumElements == kHighwayElements && (ctx.mesh.Stride == 32 || ctx.mesh.Stride == 36);
	if (!highwayDraw || !ctx.inSong || !on_.load(std::memory_order_relaxed))
		return { DrawOutcome::Pass };

	const auto tuning = NoteNamePolicy::Unpack(packedTuning_.load(std::memory_order_relaxed));
	if (!tuning)
		return { DrawOutcome::Pass };

	tuning_ = *tuning;

	const bool openString = IsOpenStringGem(ctx.mesh);
	if (ctx.mesh == Mesh{ 32, 6, 8 })
		ReadFretWires(ctx.device);
	else if (openString || IsFrettedGem(ctx.mesh))
		CollectGems(ctx.device, openString);
	else if (ctx.mesh == Mesh{ 32, 2, 4 } && HasTexture(ctx.device, 64, 128))
		CollectStems(ctx.device);
	else if (ctx.mesh == Mesh{ 32, 2, 4 } && HasTexture(ctx.device, 512, 64) && ReplaceDigits(ctx.device))
		return { DrawOutcome::Hide };

	return { DrawOutcome::Pass };
}

void NoteNamesMod::ReadFretWires(IDirect3DDevice9* device) {
	if (!ReadInstances(device, 1, instances_) || instances_.size() != fretWires_.size())
		return;

	for (size_t i = 0; i < fretWires_.size(); i++)
		fretWires_[i] = instances_[i].Y();
}

/// Open strings have no number and so get no name, but they are part of chords.
void NoteNamesMod::CollectGems(IDirect3DDevice9* device, bool openString) {
	const bool read = ReadInstances(device, 1, instances_) && ReadInstances(device, 2, colors_);
	if (!read || instances_.size() != colors_.size())
		return;

	for (size_t i = 0; i < instances_.size() && gems_.size() < kMaxGems; i++) {
		const Instance& instance = instances_[i];
		const int string = StringOf(colors_[i], instance.Z());
		const int fret = openString ? 0 : FretAt(instance.Y());
		if (!NoteNamePolicy::PitchClass(string, fret, tuning_))
			continue;

		// The same gem can be drawn in several layers.
		const bool known = std::ranges::any_of(gems_, [&](const Gem& other) {
			return other.string == string && other.fret == fret && AtSameTime(other.x, instance.X());
		});
		if (!known)
			gems_.push_back({ instance.X(), instance.Z(), string, fret });
	}
}

/// The end of a slide has a number but no gem. Its stem, drawn before the numbers, has the color of the string.
void NoteNamesMod::CollectStems(IDirect3DDevice9* device) {
	const bool read = ReadInstances(device, 1, instances_) && ReadInstances(device, 2, colors_);
	if (!read || instances_.size() != colors_.size())
		return;

	for (size_t i = 0; i < instances_.size() && stems_.size() < kMaxGems; i++) {
		// All stems stand on the highway, so their height doesn't tell the string of a deactivated note.
		const int string = ColorRow(colors_[i]) % 8;
		const int fret = FretAt(instances_[i].Y());
		if (NoteNamePolicy::PitchClass(string, fret, tuning_))
			stems_.push_back({ instances_[i].X(), instances_[i].Z(), string, fret });
	}
}

/// Returns true if the whole draw was replaced. Otherwise the game draws what is left of it: numbers whose note isn't
/// known, and lane markers, which share a draw with the numbers in the frame they appear in.
bool NoteNamesMod::ReplaceDigits(IDirect3DDevice9* device) {
	// Without the atlas there's nothing to show instead.
	if (!atlas_ || !ReadInstances(device, 2, colors_))
		return false;

	const auto underNote = [](float color) { return std::fabs(color - kNoteDigitColor) < 0.01f; };
	if (std::ranges::none_of(colors_, underNote) || !ReadInstances(device, 1, instances_) || instances_.size() != colors_.size())
		return false;

	pendingLabels_.clear();
	std::vector<UINT> replaced;
	for (UINT i = 0; i < instances_.size(); i++) {
		if (underNote(colors_[i]) && AddLabels(instances_[i]))
			replaced.push_back(i);
	}

	const bool all = replaced.size() == instances_.size();
	if (replaced.empty() || (!all && !HideInstances(device, 1, replaced)))
		return false;

	viewProjection_ = shaderConstants_;
	for (const Label& label : pendingLabels_)
		AddLabel(label);

	return all;
}

/// A number belongs to the gems on the same fret at the same time.
bool NoteNamesMod::AddLabels(const Instance& digit) {
	const int fret = FretAt(digit.Y());
	if (fret < 1)
		return false;

	const auto belongs = [&](const Gem& gem) { return gem.fret == fret && AtSameTime(gem.x, digit.X()); };
	std::vector<Gem> notes;
	std::ranges::copy_if(gems_, std::back_inserter(notes), belongs);
	if (notes.empty())
		std::ranges::copy_if(stems_, std::back_inserter(notes), belongs);

	if (notes.empty()) {
		const std::vector<Gem> repeated = ChordBefore(digit.X());
		std::ranges::copy_if(repeated, std::back_inserter(notes), [&](const Gem& gem) { return gem.fret == fret; });
	}

	if (notes.empty())
		return false;

	// Several strings on the same fret share one number: stack their names, smaller, in the order of the gems.
	std::ranges::sort(notes, {}, &Gem::z);
	const float scale = notes.size() > 1 ? kStackedScale : 1.f;
	const float y = (fretWires_[fret - 1] + fretWires_[fret]) / 2.f;
	float z = digit.Z();
	for (const Gem& note : notes) {
		pendingLabels_.push_back({ digit.X(), y, z, scale, note.string, fret });
		z += kLabelHeight * 0.7f * scale;
	}

	return true;
}

/// Frets from 10 up have two digits, which are separate draws of the same number.
void NoteNamesMod::AddLabel(const Label& label) {
	const bool known = std::ranges::any_of(labels_, [&](const Label& other) {
		return other.string == label.string && other.fret == label.fret && AtSameTime(other.x, label.x);
	});
	if (!known)
		labels_.push_back(label);
}

// ---- Where things are on the fretboard -------------------------------------------------------------

/// Fret whose space contains this position, or -1. A left-handed highway has the wires in descending order.
int NoteNamesMod::FretAt(float y) const {
	for (int fret = 1; fret < static_cast<int>(fretWires_.size()); fret++) {
		const auto [low, high] = std::minmax(fretWires_[fret - 1], fretWires_[fret]);
		if (y >= low && y <= high)
			return fret;
	}

	return -1;
}

/// String of a gem, or -1.
int NoteNamesMod::StringOf(float colorCoordinate, float height) {
	const int row = ColorRow(colorCoordinate);
	if (row < 0)
		return -1;

	const int string = row % 8;
	if (string < NoteNamePolicy::kStrings) {
		stringHeight_[string] = height;
		stringHeightKnown_[string] = true;
		return string;
	}

	// A deactivated note's color doesn't tell the string, but its height does.
	int closest = -1;
	float closestDistance = 0.5f;
	for (int i = 0; i < NoteNamePolicy::kStrings; i++) {
		const float distance = std::fabs(stringHeight_[i] - height);
		if (stringHeightKnown_[i] && distance < closestDistance) {
			closest = i;
			closestDistance = distance;
		}
	}

	return closest;
}

// ---- Chords ----------------------------------------------------------------------------------------

/// All notes played at this position, if there are at least two.
std::vector<NoteNamesMod::Gem> NoteNamesMod::ChordAt(float x) const {
	std::vector<Gem> chord;
	std::ranges::copy_if(gems_, std::back_inserter(chord), [&](const Gem& gem) { return AtSameTime(gem.x, x); });
	if (chord.size() < 2)
		chord.clear();

	return chord;
}

/// The closest chord that is played before this position.
std::vector<NoteNamesMod::Gem> NoteNamesMod::ChordBefore(float x) const {
	const Gem* closest = nullptr;
	for (const Gem& gem : gems_) {
		const bool earlier = gem.x > x + kSameTime;
		const bool closer = !closest || gem.x < closest->x;
		if (earlier && closer && !ChordAt(gem.x).empty())
			closest = &gem;
	}

	return closest ? ChordAt(closest->x) : playedChord_;
}

/// Remembers the last chord that reached the strings, in case it's repeated after its gems are gone.
void NoteNamesMod::FollowChords() {
	const float songTime = SongSession::GetSongTime();
	const bool jumped = songTime < lastSongTime_ - 1.f || songTime > lastSongTime_ + 3.f;
	lastSongTime_ = songTime;
	if (jumped) {
		playedChord_.clear();
		nextChord_.clear();
	}

	std::vector<Gem> chord;
	for (const Gem& gem : gems_) {
		const bool closer = chord.empty() || gem.x > chord[0].x;
		if (!closer)
			continue;

		std::vector<Gem> candidate = ChordAt(gem.x);
		if (!candidate.empty())
			chord = std::move(candidate);
	}

	// Chords only move closer, so when the closest one is suddenly further away, the one before it has been played.
	const bool wasNear = !nextChord_.empty() && nextChord_[0].x > kNearStrings;
	const bool passed = wasNear && (chord.empty() || chord[0].x < nextChord_[0].x - 1.f);
	if (passed)
		playedChord_ = nextChord_;

	nextChord_ = std::move(chord);
}

// ---- Once per frame (render thread, inside the ImGui frame) ----------------------------------------

void NoteNamesMod::OnFrame() {
	if (!on_.load(std::memory_order_relaxed)) {
		gems_.clear();
		stems_.clear();
		labels_.clear();
		playedChord_.clear();
		nextChord_.clear();
		return;
	}

	DrawLabels();
	FollowChords();
	gems_.clear();
	stems_.clear();
	labels_.clear();
}

void NoteNamesMod::DrawLabels() {
	if (labels_.empty() || !atlas_)
		return;

	IDirect3DDevice9* device = nullptr;
	if (FAILED(atlas_->GetDevice(&device)) || !device)
		return;

	// The device outlives this frame; the reference was only needed to get it.
	device->Release();

	// Nearest last, so it ends up on top.
	std::ranges::sort(labels_, {}, &Label::x);

	ImDrawList* list = ImGui::GetBackgroundDrawList();
	list->AddCallback(EnableMipmaps, device);

	const ImVec2 screen = ImGui::GetIO().DisplaySize;
	for (const Label& label : labels_) {
		const auto name = NoteNamePolicy::PitchClass(label.string, label.fret, tuning_);
		const float opacity = (std::min)((label.x - kFadeStart) / (kFadeEnd - kFadeStart), 1.f);
		if (!name || opacity <= 0.f)
			continue;

		// An upright rectangle across the highway, like the digits: top left, top right, bottom right, bottom left.
		constexpr float kSide[4] = { -0.5f, 0.5f, 0.5f, -0.5f };
		constexpr float kUp[4] = { 0.5f, 0.5f, -0.5f, -0.5f };
		ImVec2 corners[4];
		bool inFront = true;
		for (int i = 0; i < 4; i++) {
			const float y = label.y + kSide[i] * kLabelWidth * label.scale;
			const float z = label.z + kUp[i] * kLabelHeight * label.scale;
			const auto project = [&](int row) {
				const auto& r = viewProjection_[row];
				return r[0] * label.x + r[1] * y + r[2] * z + r[3];
			};

			const float w = project(3);
			inFront = inFront && w > 1.f;
			corners[i].x = (project(0) / w * 0.5f + 0.5f) * screen.x;
			corners[i].y = (0.5f - project(1) / w * 0.5f) * screen.y;
		}

		if (!inFront)
			continue;

		const float left = static_cast<float>(*name % kColumns * kCellWidth) / kAtlasSize;
		const float top = static_cast<float>(*name / kColumns * kCellHeight) / kAtlasSize;
		const float right = left + static_cast<float>(kCellWidth) / kAtlasSize;
		const float bottom = top + static_cast<float>(kCellHeight) / kAtlasSize;
		const ImU32 digitYellow = IM_COL32(0xF5, 0xB0, 0x41, static_cast<int>(opacity * 255.f));
		list->AddImageQuad(atlas_, corners[0], corners[1], corners[2], corners[3],
			ImVec2(left, top), ImVec2(right, top), ImVec2(right, bottom), ImVec2(left, bottom), digitYellow);
	}

	list->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
}

// ---- Texture with the names (render thread) --------------------------------------------------------

/// White names with a thin dark edge, colored when drawn. In the managed pool, so it survives a device reset.
void NoteNamesMod::CreateAtlas(IDirect3DDevice9* device) {
	if (atlas_)
		return;

	const std::vector<DWORD> pixels = RenderNames();
	if (pixels.empty())
		return;

	IDirect3DTexture9* texture = nullptr;
	if (FAILED(device->CreateTexture(kAtlasSize, kAtlasSize, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr)))
		return;

	D3DLOCKED_RECT locked{};
	if (FAILED(texture->LockRect(0, &locked, nullptr, 0))) {
		texture->Release();
		return;
	}

	for (int y = 0; y < kAtlasSize; y++) {
		DWORD* row = reinterpret_cast<DWORD*>(static_cast<BYTE*>(locked.pBits) + y * locked.Pitch);
		for (int x = 0; x < kAtlasSize; x++) {
			const int text = static_cast<int>(pixels[y * kAtlasSize + x] & 0xFF);
			row[x] = D3DCOLOR_ARGB(OutlineAt(pixels, x, y), text, text, text);
		}
	}

	texture->UnlockRect(0);
	texture->GenerateMipSubLevels();
	atlas_ = texture;
}

void NoteNamesMod::ReleaseAtlas() {
	if (atlas_)
		atlas_->Release();

	atlas_ = nullptr;
}

static Framework::ModRegistrar<NoteNamesMod> _noteNamesReg;
