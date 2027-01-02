// Dynamic Static Long Hair Over Breast
//
// Long non-SMP hair is a fixed shape: it sinks into a bigger chest or floats over a smaller one.
// This plugin reads the body + outfit an actor really has on screen (after OBody / RaceMenu
// morphs) and lays the front hair on it. Only the hair vertices of the loaded 3D change: no
// plugin records, no files. The SKSE co-save only keeps the actors you fitted or undid by hand.
//
// Automatic: every loaded actor with long hair is fitted, and again when the 3D reloads or the
// body / outfit changes. Hotkey = fit / undo on the actor under the crosshair; an undone actor
// keeps the original hair. Meshes are read and written on the main thread, the maths runs on a
// worker thread.

#include "RE/Skyrim.h"
#include "SKSE/SKSE.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "HairFit.h"
#include "SKSEMenuFramework.h"

#undef GetObject
#undef min
#undef max

using namespace std::literals;

namespace
{
	namespace logger = SKSE::log;
	using HairFit::V3;

	constexpr auto  kIniPath = L"Data/SKSE/Plugins/DynamicStaticLongHairOverBreast.ini";
	constexpr float kMinChestShare = 0.02f;

	struct Settings
	{
		std::uint32_t   hotkey = 0x44;  // F10
		bool            automatic = true;
		bool            womenOnly = true;  // automatic mode only
		float           dressed = 1.f;     // how closely hair follows an outfit, 0-1
		float           bare = 1.f;        // the same on bare skin
		HairFit::Params fit;
	} g_settings;

	struct HairState
	{
		std::uint64_t                 id = 0;
		RE::NiPointer<RE::BSGeometry> geometry;  // keeps the address from being reused
		std::vector<RE::NiPoint4>     original;
		std::vector<RE::NiPoint4>     written;
		std::vector<RE::NiPoint3>     originalMorph;  // expression base data, if the hair has it
		bool                          fitted = false;
	};

	std::mutex                                            g_lock;
	std::unordered_map<RE::FormID, std::vector<HairState>> g_states;
	std::string                                           g_report = "Nothing done yet.";
	RE::ActorHandle                                       g_target;

	struct Watch
	{
		std::uint64_t seen = 0;     // body signature at the last check
		std::uint64_t fitted = 0;   // body signature the hair was fitted to
		std::uint64_t pending = 0;  // body signature of the job on the worker thread
		std::uint32_t revision = 0; // settings the hair was fitted with
		bool          manual = false;
	};
	std::unordered_map<RE::FormID, Watch> g_watched;   // actors that should stay fitted
	std::unordered_set<RE::FormID>        g_excluded;  // undone by hand, left alone
	std::uint32_t                         g_revision = 1;
	std::uint64_t                         g_nextID = 1;
	std::atomic_bool                                      g_waitKey = false;

	// ---- Settings ---------------------------------------------------------------------------

	float ReadFloat(const wchar_t* a_key, float a_default)
	{
		wchar_t buf[64]{};
		GetPrivateProfileStringW(L"Fit", a_key, L"", buf, 64, kIniPath);
		wchar_t*    end = nullptr;
		const float v = std::wcstof(buf, &end);
		return end != buf && std::isfinite(v) ? v : a_default;
	}

	void LoadSettings()
	{
		g_settings.hotkey = GetPrivateProfileIntW(L"General", L"iHotkey", g_settings.hotkey, kIniPath);
		g_settings.automatic = GetPrivateProfileIntW(L"General", L"bAutoFit", 1, kIniPath) != 0;
		g_settings.womenOnly = GetPrivateProfileIntW(L"General", L"bAutoWomenOnly", 1, kIniPath) != 0;
		g_settings.dressed = std::clamp(ReadFloat(L"fOutfit", g_settings.dressed), 0.f, 1.f);
		auto& f = g_settings.fit;
		f.margin = std::clamp(ReadFloat(L"fGap", f.margin), 0.f, 3.f);
		f.thick = std::clamp(ReadFloat(L"fThickness", f.thick), 0.f, 1.f);
		f.maxThick = std::clamp(ReadFloat(L"fMaxThickness", f.maxThick), 0.f, 8.f);
		f.fall = std::clamp(ReadFloat(L"fFall", f.fall), 0.f, 1.5f);
		f.sag = std::clamp(ReadFloat(L"fSag", f.sag), 0.f, 1.f);
		f.hug = std::clamp(ReadFloat(L"fHugSides", f.hug), 0.f, 1.f);
		g_settings.bare = std::clamp(ReadFloat(L"fBareSkin", g_settings.bare), 0.f, 1.f);
		f.snug = std::clamp(ReadFloat(L"fSnug", f.snug), 0.f, 1.f);
		f.smooth = std::clamp(ReadFloat(L"fSmoothness", f.smooth), 0.5f, 5.f);
	}

	void SaveSettings()
	{
		WritePrivateProfileStringW(L"General", L"iHotkey", std::to_wstring(g_settings.hotkey).c_str(), kIniPath);
		WritePrivateProfileStringW(L"General", L"bAutoFit", g_settings.automatic ? L"1" : L"0", kIniPath);
		WritePrivateProfileStringW(L"General", L"bAutoWomenOnly", g_settings.womenOnly ? L"1" : L"0", kIniPath);
		const auto& f = g_settings.fit;
		for (const auto& [key, value] : { std::pair{ L"fGap", f.margin }, { L"fThickness", f.thick }, { L"fMaxThickness", f.maxThick }, { L"fFall", f.fall }, { L"fSag", f.sag }, { L"fHugSides", f.hug }, { L"fSmoothness", f.smooth }, { L"fSnug", f.snug }, { L"fOutfit", g_settings.dressed }, { L"fBareSkin", g_settings.bare } })
			WritePrivateProfileStringW(L"Fit", key, std::format(L"{:.2f}", value).c_str(), kIniPath);
	}

	// ---- Mesh access ------------------------------------------------------------------------

	using BoneMap = std::map<std::string, RE::NiTransform, std::less<>>;  // bone -> bind space

	bool IsHairMaterial(RE::BSGeometry* a_geo)
	{
		const auto shader = a_geo->GetGeometryRuntimeData().shaderProperty.get();
		const auto lighting = shader ? netimmerse_cast<RE::BSLightingShaderProperty*>(shader) : nullptr;
		const auto material = lighting ? lighting->GetBaseMaterial() : nullptr;
		return material && material->GetFeature() == RE::BSShaderMaterial::Feature::kHairTint;
	}

	bool IsSkin(RE::BSGeometry* a_geo)
	{
		const auto shader = a_geo->GetGeometryRuntimeData().shaderProperty.get();
		const auto lighting = shader ? netimmerse_cast<RE::BSLightingShaderProperty*>(shader) : nullptr;
		const auto material = lighting ? lighting->GetBaseMaterial() : nullptr;
		return material && material->GetFeature() == RE::BSShaderMaterial::Feature::kFaceGenRGBTint;
	}

	bool IsSolid(RE::BSGeometry* a_geo)
	{
		const auto shader = a_geo->GetGeometryRuntimeData().shaderProperty.get();
		return shader && netimmerse_cast<RE::BSLightingShaderProperty*>(shader);
	}

	template <class F>
	void ForEachBone(RE::BSGeometry* a_geo, F&& a_func)
	{
		const auto skin = a_geo->GetGeometryRuntimeData().skinInstance.get();
		const auto data = skin ? skin->skinData.get() : nullptr;
		if (!data || !skin->bones)
			return;
		for (std::uint32_t i = 0; i < data->GetBoneCount(); ++i)
			if (const auto bone = skin->bones[i]; bone && !bone->name.empty())
				a_func(std::string_view(bone->name.c_str()), data->GetBoneDataSkinToBone(i));
	}

	// Mesh space -> common bind space, through any bone that is already known. New bones of the
	// mesh are added, so head-only hair can still be placed through the head mesh.
	bool Resolve(RE::BSGeometry* a_geo, BoneMap& a_bones, RE::NiTransform& a_out)
	{
		bool found = false;
		if (a_bones.empty()) {
			// The first mesh with Spine2 defines the space. Some outfits are skinned in a space of
			// their own (origin elsewhere): those are moved to the standard bind pose of Spine2.
			ForEachBone(a_geo, [&](std::string_view name, const RE::NiTransform& toBone) {
				if (!found && name == "NPC Spine2 [Spn2]"sv) {
					a_out = RE::NiTransform{};
					const auto offset = toBone.Invert().translate - RE::NiPoint3{ 0.f, -5.93f, 91.25f };
					if (offset.Length() > 8.f || toBone.rotate.entry[1][1] < 0.9f || toBone.rotate.entry[2][2] < 0.9f) {
						RE::NiTransform standard;
						standard.rotate.entry[1][1] = standard.rotate.entry[2][2] = 0.991f;
						standard.rotate.entry[1][2] = 0.1336f;
						standard.rotate.entry[2][1] = -0.1336f;
						standard.translate = { 0.f, -5.93f, 91.25f };
						a_out = standard * toBone;
					}
					a_bones.emplace(name, a_out * toBone.Invert());
					found = true;
				}
			});
		} else {
			for (const auto wanted : { "NPC Spine2 [Spn2]"sv, "NPC Head [Head]"sv, ""sv }) {
				ForEachBone(a_geo, [&](std::string_view name, const RE::NiTransform& toBone) {
					if (found || (!wanted.empty() && name != wanted))
						return;
					if (const auto it = a_bones.find(name); it != a_bones.end()) {
						a_out = it->second * toBone;
						found = true;
					}
				});
				if (found)
					break;
			}
		}
		if (found)
			ForEachBone(a_geo, [&](std::string_view name, const RE::NiTransform& toBone) {
				if (a_bones.find(name) == a_bones.end())
					a_bones.emplace(name, a_out * toBone.Invert());
			});
		return found;
	}

	struct MeshCopy
	{
		std::string                name;
		bool                       skin = false;
		RE::NiTransform            toBind;
		std::vector<RE::NiPoint3>  vertices;
		std::vector<std::uint16_t> triangles;
	};

	// Current (morphed) vertices and triangles of a skinned mesh.
	void CopyMesh(RE::BSGeometry* a_geo, const RE::NiTransform& a_toBind, std::vector<MeshCopy>& a_out)
	{
		const auto skin = a_geo->GetGeometryRuntimeData().skinInstance.get();
		const auto part = skin ? skin->skinPartition.get() : nullptr;
		if (!part)
			return;
		const std::uint8_t* last = nullptr;
		for (std::uint32_t p = 0; p < part->numPartitions; ++p) {
			const auto& section = part->partitions[p];
			const auto  buffer = section.buffData;
			if (!buffer || !buffer->rawVertexData || !section.triList || !buffer->vertexDesc.HasFlag(RE::BSGraphics::Vertex::VF_VERTEX))
				continue;
			std::uint64_t desc;
			std::memcpy(&desc, &buffer->vertexDesc, sizeof(desc));
			const std::size_t stride = (desc & 0xF) * 4;
			const auto        count = part->vertexCount;
			if (stride < 12 || !count)
				continue;
			if (buffer->rawVertexData != last) {  // normally all partitions share one buffer
				last = buffer->rawVertexData;
				auto& copy = a_out.emplace_back();
				copy.name = a_geo->name.c_str();
				copy.skin = IsSkin(a_geo);
				copy.toBind = a_toBind;
				copy.vertices.resize(count);
				for (std::uint32_t i = 0; i < count; ++i)
					std::memcpy(&copy.vertices[i], last + i * stride, 12);
			}
			auto& triangles = a_out.back().triangles;
			triangles.insert(triangles.end(), section.triList, section.triList + section.triangles * 3);
		}
	}

	struct DynamicLock
	{
		explicit DynamicLock(RE::BSDynamicTriShape* a_shape) : lock(a_shape->GetDynamicTrishapeRuntimeData().lock) { lock.Lock(); }
		~DynamicLock() { lock.Unlock(); }
		RE::BSSpinLock& lock;
	};

	bool ReadDynamic(RE::BSGeometry* a_geo, std::vector<RE::NiPoint4>& a_out)
	{
		const auto shape = a_geo->AsDynamicTriShape();
		if (!shape)
			return false;
		const std::size_t count = shape->GetTrishapeRuntimeData().vertexCount;
		DynamicLock       lock(shape);
		const auto&       data = shape->GetDynamicTrishapeRuntimeData();
		if (!count || !data.dynamicData || data.dataSize < count * sizeof(RE::NiPoint4))
			return false;
		a_out.resize(count);
		std::memcpy(a_out.data(), data.dynamicData, count * sizeof(RE::NiPoint4));
		return true;
	}

	RE::BSFaceGenBaseMorphExtraData* GetMorphBase(RE::BSGeometry* a_geo, std::size_t a_count)
	{
		const auto extra = a_geo->GetExtraData("FOD");
		const auto fod = extra ? netimmerse_cast<RE::BSFaceGenBaseMorphExtraData*>(extra) : nullptr;
		return fod && fod->vertexData && fod->modelVertexCount == a_count ? fod : nullptr;
	}

	void WriteHair(HairState& a_state, const std::vector<RE::NiPoint4>& a_data, bool a_original)
	{
		const auto shape = a_state.geometry->AsDynamicTriShape();
		if (!shape)
			return;
		{
			DynamicLock lock(shape);
			auto&       data = shape->GetDynamicTrishapeRuntimeData();
			if (!data.dynamicData || data.dataSize < a_data.size() * sizeof(RE::NiPoint4))
				return;
			std::memcpy(data.dynamicData, a_data.data(), a_data.size() * sizeof(RE::NiPoint4));
		}
		// Expressions are rebuilt from this copy; without it the game could restore the old shape.
		if (const auto fod = GetMorphBase(shape, a_state.originalMorph.size()); fod && !a_state.originalMorph.empty())
			for (std::size_t i = 0; i < a_state.originalMorph.size(); ++i) {
				auto v = a_state.originalMorph[i];
				if (!a_original)
					v += RE::NiPoint3{ a_data[i].x - a_state.original[i].x, a_data[i].y - a_state.original[i].y, a_data[i].z - a_state.original[i].z };
				fod->vertexData[i] = v;
			}
	}

	bool StillApplied(const HairState& a_state)
	{
		std::vector<RE::NiPoint4> now;
		return ReadDynamic(a_state.geometry.get(), now) && now.size() == a_state.written.size() &&
		       std::memcmp(now.data(), a_state.written.data(), now.size() * sizeof(RE::NiPoint4)) == 0;
	}

	// ---- Fit / undo ---------------------------------------------------------------------------

	void Report(std::string a_text, bool a_hud)
	{
		logger::info("{}", a_text);
		if (a_hud)
			RE::SendHUDMessage::ShowHUDMessage(a_text.c_str());
		g_report = std::move(a_text);
	}

	void DropDeadStates()
	{
		for (auto it = g_states.begin(); it != g_states.end();) {
			std::erase_if(it->second, [](const HairState& s) { return s.geometry->GetRefCount() <= 1 || !s.geometry->parent; });
			it = it->second.empty() ? g_states.erase(it) : std::next(it);
		}
	}

	bool Undo(RE::Actor* a_actor)
	{
		const auto it = g_states.find(a_actor->GetFormID());
		bool       done = false;
		if (it != g_states.end())
			for (auto& s : it->second)
				if (s.fitted) {
					WriteHair(s, s.original, true);
					s.fitted = false;
					done = true;
				}
		return done;
	}

	void Collect(RE::NiAVObject* a_root, RE::NiAVObject* a_face, std::vector<RE::BSGeometry*>& a_body, std::vector<RE::BSGeometry*>& a_head)
	{
		RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* geo) {
			if (geo->GetGeometryRuntimeData().skinInstance) {
				bool inFace = false;
				for (auto p = geo->parent; p && !inFace; p = p->parent)
					inFace = p == a_face;
				if (inFace)
					a_head.push_back(geo);
				else if (!geo->GetAppCulled() && IsSolid(geo) && !IsHairMaterial(geo) && std::string_view(geo->name.c_str()).find("Ovl"sv) == std::string_view::npos)
					a_body.push_back(geo);  // RaceMenu overlays are copies of the body
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
	}

	// Changes when a mesh is added, removed or reshaped (OBody, RaceMenu, weight, new outfit, reload).
	std::uint64_t Signature(const std::vector<RE::BSGeometry*>& a_body, const std::vector<RE::BSGeometry*>& a_head)
	{
		std::uint64_t h = 14695981039346656037ull;
		auto          mix = [&](const void* a_data, std::size_t a_size) {
            for (std::size_t i = 0; i < a_size; ++i)
                h = (h ^ static_cast<const std::uint8_t*>(a_data)[i]) * 1099511628211ull;
		};
		for (const auto geo : a_head)
			mix(&geo, sizeof(geo));
		for (const auto geo : a_body) {
			const auto part = geo->GetGeometryRuntimeData().skinInstance->skinPartition.get();
			const auto buffer = part && part->numPartitions ? part->partitions[0].buffData : nullptr;
			if (!buffer || !buffer->rawVertexData)
				continue;
			std::uint64_t desc;
			std::memcpy(&desc, &buffer->vertexDesc, sizeof(desc));
			const std::size_t stride = (desc & 0xF) * 4;
			mix(&part->vertexCount, sizeof(part->vertexCount));
			if (stride >= 12)
				for (std::uint32_t i = 0; i < part->vertexCount; i += 41)
					mix(buffer->rawVertexData + i * stride, 12);
		}
		return h ? h : 1;
	}

	// Everything one fit needs, without pointers into the engine, so it can run on any thread.
	struct Job
	{
		struct Hair
		{
			std::uint64_t             state = 0;
			std::string               name;
			RE::NiTransform           toBind;
			std::vector<RE::NiPoint4> data;  // in: original, out: fitted
		};

		RE::FormID            actor = 0;
		std::string           name;
		std::uint64_t         signature = 0;
		std::uint32_t         revision = 0;
		HairFit::Params       params;
		float                 dressed = 1.f, bare = 1.f;  // closeness
		double                copied = 0;  // ms on the main thread
		std::vector<MeshCopy> body;
		std::vector<Hair>     hair;
		bool                  ok = false;
		std::string           report;
	};

	// Main thread. Empty result: nothing to fit, the reason is in a_why.
	std::unique_ptr<Job> Prepare(RE::Actor* a_actor, std::string& a_why)
	{
		const auto start = std::chrono::steady_clock::now();
		const auto id = a_actor->GetFormID();
		const auto root = a_actor->Get3D(false);
		const auto face = a_actor->GetFaceNodeSkinned();
		if (!root || !face) {
			a_why = "no loaded body or head";
			return nullptr;
		}
		std::vector<RE::BSGeometry*> body, head;
		Collect(root, face, body, head);

		auto job = std::make_unique<Job>();
		job->actor = id;
		job->name = a_actor->GetDisplayFullName();
		job->dressed = g_settings.dressed;
		job->bare = g_settings.bare;
		job->signature = Signature(body, head);
		job->revision = g_revision;
		job->params = g_settings.fit;

		struct Placed
		{
			RE::BSGeometry* geo;
			RE::NiTransform toBind;
		};
		BoneMap             bones;
		std::vector<Placed> placed;
		for (bool progress = true; progress && !body.empty();) {
			progress = false;
			for (auto it = body.begin(); it != body.end();) {
				RE::NiTransform toBind;
				if (Resolve(*it, bones, toBind)) {
					placed.push_back({ *it, toBind });
					it = body.erase(it);
					progress = true;
				} else
					++it;
			}
		}
		if (bones.empty()) {
			a_why = "no usable body mesh";
			return nullptr;
		}

		// Hair. Two rounds, so head-only hair can use the head mesh as a bridge.
		auto& states = g_states[id];
		std::erase_if(states, [&](const HairState& s) { return std::ranges::find(head, s.geometry.get()) == head.end(); });
		for (int round = 0; round < 2; ++round)
			for (auto*& geo : head) {
				RE::NiTransform toBind;
				if (!geo || !Resolve(geo, bones, toBind))
					continue;
				const auto current = std::exchange(geo, nullptr);
				auto       state = std::ranges::find_if(states, [&](const HairState& s) { return s.geometry.get() == current; });
				if (state == states.end()) {
					HairState fresh;
					if (!ReadDynamic(current, fresh.original))
						continue;
					std::vector<V3> points(fresh.original.size());
					for (std::size_t i = 0; i < points.size(); ++i) {
						const auto v = toBind * RE::NiPoint3{ fresh.original[i].x, fresh.original[i].y, fresh.original[i].z };
						points[i] = { v.x, v.y, v.z };
					}
					bool smp = false;
					ForEachBone(current, [&](std::string_view bone, const RE::NiTransform&) { smp |= !bone.starts_with("NPC "sv); });
					if (smp || HairFit::ChestShare(points) < kMinChestShare)
						continue;
					fresh.id = g_nextID++;
					fresh.geometry.reset(current);
					if (const auto fod = GetMorphBase(current, fresh.original.size()))
						fresh.originalMorph.assign(fod->vertexData, fod->vertexData + fod->modelVertexCount);
					states.push_back(std::move(fresh));
					state = std::prev(states.end());
				}
				job->hair.push_back({ state->id, current->name.c_str(), toBind, state->original });
			}
		if (states.empty())
			g_states.erase(id);
		if (job->hair.empty()) {
			a_why = "no long static hair over the chest";
			return nullptr;
		}
		for (const auto& p : placed)
			CopyMesh(p.geo, p.toBind, job->body);
		job->copied = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		return job;
	}

	// Any thread.
	void Compute(Job& a_job)
	{
		const auto       start = std::chrono::steady_clock::now();
		HairFit::Surface surface;
		for (const auto& mesh : a_job.body) {
			std::vector<V3> v(mesh.vertices.size());
			for (std::size_t i = 0; i < v.size(); ++i) {
				const auto q = mesh.toBind * mesh.vertices[i];
				v[i] = { q.x, q.y, q.z };
			}
			const auto& t = mesh.triangles;
			for (std::size_t i = 0; i + 2 < t.size(); i += 3)
				if (t[i] < v.size() && t[i + 1] < v.size() && t[i + 2] < v.size())
					surface.AddTriangle(v[t[i]], v[t[i + 1]], v[t[i + 2]], a_job.params.armX, mesh.skin);
		}
		if (!surface.Valid()) {
			a_job.report = std::format("{}: could not read the chest surface ({} meshes, {} triangles).", a_job.name, a_job.body.size(), surface.triangles);
			return;
		}

		const float bareness = surface.Bareness();
		a_job.params = HairFit::Closer(a_job.params, a_job.dressed + (a_job.bare - a_job.dressed) * bareness);

		std::vector<std::vector<V3>>        points;
		std::vector<const std::vector<V3>*> layers;
		HairFit::Stats                      before, after;
		auto                                add = [](HairFit::Stats& s, const HairFit::Stats& o) { s.front += o.front; s.below += o.below; s.floating += o.floating; s.deepest = std::min(s.deepest, o.deepest); };
		points.reserve(a_job.hair.size());
		for (const auto& h : a_job.hair) {
			auto& v = points.emplace_back(h.data.size());
			for (std::size_t i = 0; i < v.size(); ++i) {
				const auto q = h.toBind * RE::NiPoint3{ h.data[i].x, h.data[i].y, h.data[i].z };
				v[i] = { q.x, q.y, q.z };
			}
			layers.push_back(&v);
			add(before, surface.Measure(v));
		}
		const HairFit::Layers hairLayers(layers);
		const auto drape = surface.Drape(a_job.params, hairLayers.inner);
		int                           moved = 0;
		const auto                    old = points;
		std::vector<std::vector<V3>*> fitted;
		for (auto& v : points) {
			moved += HairFit::Refit(v, surface, drape, hairLayers, a_job.params);
			fitted.push_back(&v);
		}
		HairFit::Press(fitted, surface, a_job.params);
		for (std::size_t n = 0; n < points.size(); ++n) {
			const auto& v = points[n];
			auto&       data = a_job.hair[n].data;
			const auto  toMesh = a_job.hair[n].toBind.Invert();
			add(after, surface.Measure(v));
			for (std::size_t i = 0; i < v.size(); ++i) {
				if (old[n][i].x == v[i].x && old[n][i].y == v[i].y && old[n][i].z == v[i].z)
					continue;
				const auto q = toMesh * RE::NiPoint3{ v[i].x, v[i].y, v[i].z };
				data[i].x = q.x;
				data[i].y = q.y;
				data[i].z = q.z;
			}
		}
		const auto pct = [](int a, int b) { return b ? 100 * a / b : 0; };
		const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		a_job.ok = true;
		a_job.report = std::format("{}: hair fitted. Inside body {}% -> {}%, floating {}% -> {}%. {} vertices, {:.0f} ms ({:.1f} ms in the game thread). Bare {:.0f}%. [{}]", a_job.name,
			pct(before.below, before.front), pct(after.below, after.front), pct(before.floating, before.front), pct(after.floating, after.front), moved, ms, a_job.copied, 100 * bareness, a_job.hair.front().name);
	}

	// Main thread.
	void Apply(Job& a_job)
	{
		const auto it = g_states.find(a_job.actor);
		if (!a_job.ok || it == g_states.end())
			return;
		for (auto& h : a_job.hair)
			for (auto& s : it->second)
				if (s.id == h.state && s.original.size() == h.data.size()) {
					WriteHair(s, h.data, false);
					s.written = std::move(h.data);
					s.fitted = true;
					break;
				}
	}

	void FitNow(RE::Actor* a_actor, bool a_hud)
	{
		std::string why;
		auto&       watch = g_watched[a_actor->GetFormID()];
		const auto  job = Prepare(a_actor, why);
		watch.manual = true;
		watch.pending = 0;
		if (!job)
			return Report(std::format("{}: {}.", a_actor->GetDisplayFullName(), why), a_hud);
		watch.seen = watch.fitted = job->signature;
		watch.revision = job->revision;
		Compute(*job);
		Apply(*job);
		Report(std::move(job->report), a_hud);
	}

	// ---- Worker thread --------------------------------------------------------------------------

	class Worker
	{
	public:
		static Worker& Get()
		{
			static auto worker = new Worker;  // never destroyed: the thread lives as long as the game
			return *worker;
		}

		std::size_t Waiting()
		{
			std::scoped_lock lock(mutex);
			return in.size();
		}

		void Push(std::unique_ptr<Job> a_job)
		{
			{
				std::scoped_lock lock(mutex);
				in.push_back(std::move(a_job));
			}
			wake.notify_one();
		}

		std::unique_ptr<Job> Pop()
		{
			std::scoped_lock lock(mutex);
			if (out.empty())
				return nullptr;
			auto job = std::move(out.front());
			out.pop_front();
			return job;
		}

	private:
		Worker()
		{
			std::thread([this] {
				SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
				for (;;) {
					std::unique_ptr<Job> job;
					{
						std::unique_lock lock(mutex);
						wake.wait(lock, [this] { return !in.empty(); });
						job = std::move(in.front());
						in.pop_front();
					}
					Compute(*job);
					std::scoped_lock lock(mutex);
					out.push_back(std::move(job));
				}
			}).detach();
		}

		std::mutex                       mutex;
		std::condition_variable          wake;
		std::deque<std::unique_ptr<Job>> in, out;
	};

	enum class Action
	{
		kFit,
		kUndo,
		kToggle
	};

	void Queue(RE::ActorHandle a_handle, Action a_action, bool a_hud)
	{
		SKSE::GetTaskInterface()->AddTask([=] {
			const auto       actor = a_handle.get();
			std::scoped_lock lock(g_lock);
			DropDeadStates();
			if (!actor)
				return Report("No actor: look at someone first.", a_hud);
			const auto id = actor->GetFormID();
			if (a_action == Action::kFit) {
				g_excluded.erase(id);
				return FitNow(actor.get(), a_hud);
			}
			const bool restored = Undo(actor.get());
			if (restored || a_action == Action::kUndo) {
				g_watched.erase(id);
				g_excluded.insert(id);
				return Report(std::format("{}: original hair restored.", actor->GetDisplayFullName()), a_hud);
			}
			g_excluded.erase(id);
			FitNow(actor.get(), a_hud);
		});
	}

	// ---- Automatic ------------------------------------------------------------------------------

	bool Wanted(RE::Actor* a_actor, bool a_manual)
	{
		if (a_manual)
			return true;
		if (!g_settings.automatic || g_excluded.contains(a_actor->GetFormID()))
			return false;
		const auto base = a_actor->GetActorBase();
		return base && (!g_settings.womenOnly || base->IsFemale());
	}

	void CheckActor(RE::FormID a_id)
	{
		const auto actor = RE::TESForm::LookupByID<RE::Actor>(a_id);
		const auto root = actor ? actor->Get3D(false) : nullptr;
		const auto face = root ? actor->GetFaceNodeSkinned() : nullptr;
		auto       it = g_watched.find(a_id);
		const bool manual = it != g_watched.end() && it->second.manual;
		if (!face) {
			if (manual)
				it->second = { .manual = true };
			else if (it != g_watched.end())
				g_watched.erase(it);
			return;
		}
		if (!Wanted(actor, manual)) {
			if (it != g_watched.end()) {
				Undo(actor);
				g_watched.erase(it);
			}
			return;
		}
		auto& watch = it != g_watched.end() ? it->second : g_watched[a_id];

		std::vector<RE::BSGeometry*> body, head;
		Collect(root, face, body, head);
		const auto sig = Signature(body, head);
		const bool stable = sig == watch.seen;  // wait until the body has stopped changing
		watch.seen = sig;
		if (sig == watch.fitted && watch.revision == g_revision) {
			if (const auto states = g_states.find(a_id); states != g_states.end())
				for (auto& s : states->second)
					if (s.fitted && !StillApplied(s))
						WriteHair(s, s.written, false);
			return;
		}
		if (!stable || watch.pending || Worker::Get().Waiting() >= 4)
			return;
		std::string why;
		if (auto job = Prepare(actor, why)) {
			watch.pending = job->signature;
			Worker::Get().Push(std::move(job));
		} else {  // short hair, no body: nothing to do until something changes
			watch.fitted = sig;
			watch.revision = g_revision;
		}
	}

	// Every frame: take finished jobs, look at a few actors. Each actor is checked about twice a second.
	void Tick()
	{
		static std::vector<RE::FormID>               round;
		static std::chrono::steady_clock::time_point next;
		std::unique_lock                             lock(g_lock, std::try_to_lock);
		if (!lock)
			return;

		if (const auto job = Worker::Get().Pop()) {
			const auto it = g_watched.find(job->actor);
			if (it != g_watched.end() && it->second.pending == job->signature) {
				it->second.pending = 0;
				// the body may have changed meanwhile: then the next check starts a new job
				if (it->second.seen == job->signature && job->revision == g_revision) {
					Apply(*job);
					it->second.fitted = job->signature;
					it->second.revision = job->revision;
					Report(std::move(job->report), false);
				}
			}
		}

		if (round.empty()) {
			const auto now = std::chrono::steady_clock::now();
			if (now < next)
				return;
			next = now + 500ms;
			DropDeadStates();
			for (const auto& [id, watch] : g_watched)
				round.push_back(id);
			if (g_settings.automatic) {
				if (const auto lists = RE::ProcessLists::GetSingleton())
					for (const auto& handle : lists->highActorHandles)
						if (const auto actor = handle.get())
							round.push_back(actor->GetFormID());
				round.push_back(0x14);
			}
			std::ranges::sort(round);
			round.erase(std::unique(round.begin(), round.end()), round.end());
		}
		for (int n = 0; n < 3 && !round.empty(); ++n) {
			CheckActor(round.back());
			round.pop_back();
		}
	}

	struct PlayerUpdate
	{
		static void thunk(RE::PlayerCharacter* a_this, float a_delta)
		{
			func(a_this, a_delta);
			Tick();
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	constexpr std::uint32_t kSerializationID = 'DSLH', kRecordActors = 'ACTR', kRecordExcluded = 'EXCL', kRecordVersion = 1;

	void OnSave(SKSE::SerializationInterface* a_intfc)
	{
		std::scoped_lock        lock(g_lock);
		std::vector<RE::FormID> fitted(0), excluded(g_excluded.begin(), g_excluded.end());
		for (const auto& [id, watch] : g_watched)
			if (watch.manual)
				fitted.push_back(id);
		for (auto& [type, ids] : { std::pair{ kRecordActors, &fitted }, { kRecordExcluded, &excluded } }) {
			std::erase_if(*ids, [](RE::FormID id) { return id >= 0xFF000000; });  // temporary references get their ID reused
			if (!a_intfc->OpenRecord(type, kRecordVersion)) {
				logger::error("could not write the co-save record");
				return;
			}
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(ids->size()));
			for (const auto id : *ids)
				a_intfc->WriteRecordData(id);
		}
	}

	void OnLoad(SKSE::SerializationInterface* a_intfc)
	{
		std::scoped_lock lock(g_lock);
		std::uint32_t    type, version, length;
		while (a_intfc->GetNextRecordInfo(type, version, length)) {
			std::uint32_t count = 0;
			if ((type != kRecordActors && type != kRecordExcluded) || version != kRecordVersion || !a_intfc->ReadRecordData(count))
				continue;
			for (std::uint32_t i = 0; i < count; ++i) {
				RE::FormID id = 0, now = 0;
				if (!a_intfc->ReadRecordData(id))
					break;
				if (!a_intfc->ResolveFormID(id, now))
					continue;
				if (type == kRecordActors)
					g_watched[now].manual = true;
				else
					g_excluded.insert(now);
			}
		}
		logger::info("save loaded, {} actors fitted by hand, {} left alone", g_watched.size(), g_excluded.size());
	}

	void OnRevert(SKSE::SerializationInterface*)
	{
		std::scoped_lock lock(g_lock);
		g_states.clear();
		g_watched.clear();
		g_excluded.clear();
	}

	RE::ActorHandle FindTarget()
	{
		if (const auto pick = RE::CrosshairPickData::GetSingleton())
			for (const auto& handles : { pick->targetActor, pick->target })
				for (int i = 0; i < (REL::Module::IsVR() ? 3 : 1); ++i)  // VR: left hand, right hand, headset
					if (const auto ref = handles[i].get())
						if (const auto actor = ref->As<RE::Actor>())
							return actor->GetHandle();
		return {};
	}

	// ---- Input --------------------------------------------------------------------------------

	bool TakeKey(const RE::InputEvent* a_event)
	{
		if (!g_waitKey || a_event->device != RE::INPUT_DEVICE::kKeyboard)
			return false;
		const auto button = a_event->AsButtonEvent();
		if (!button || !button->IsDown())
			return false;
		if (button->GetIDCode() != RE::BSWin32KeyboardDevice::Key::kEscape) {
			g_settings.hotkey = button->GetIDCode();
			SaveSettings();
		}
		g_waitKey = false;
		return true;
	}

	class InputSink final : public RE::BSTEventSink<RE::InputEvent*>
	{
	public:
		static InputSink* Get()
		{
			static InputSink sink;
			return &sink;
		}

		RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_events, RE::BSTEventSource<RE::InputEvent*>*) override
		{
			for (auto e = a_events ? *a_events : nullptr; e; e = e->next) {
				if (TakeKey(e))
					continue;
				const auto button = e->device == RE::INPUT_DEVICE::kKeyboard ? e->AsButtonEvent() : nullptr;
				if (!button || !button->IsDown() || button->GetIDCode() != g_settings.hotkey)
					continue;
				const auto ui = RE::UI::GetSingleton();
				if (!ui || ui->GameIsPaused() || ui->IsMenuOpen(RE::Console::MENU_NAME) || ui->IsMenuOpen(RE::MainMenu::MENU_NAME))
					continue;
				g_target = FindTarget();
				Queue(g_target, Action::kToggle, true);
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	// ---- Menu (SKSE Menu Framework) -------------------------------------------------------------

	void __stdcall OnMenuEvent(SKSEMenuFramework::Model::EventType a_type)
	{
		if (a_type == SKSEMenuFramework::Model::EventType::kOpenMenu)
			if (const auto target = FindTarget())
				g_target = target;
	}

	bool __stdcall OnMenuInput(RE::InputEvent* a_event)
	{
		return a_event && TakeKey(a_event);
	}

	void __stdcall RenderMenu()
	{
		namespace ui = ImGuiMCP;
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto target = g_target.get();

		ui::TextWrapped("Fits long non-SMP hair to the body and outfit an actor has right now, and keeps it fitted after loading, changing outfit or body preset.");
		ui::Separator();
		bool mode = ui::Checkbox("Fit everyone with long hair automatically", &g_settings.automatic);
		if (g_settings.automatic)
			mode |= ui::Checkbox("Women only", &g_settings.womenOnly);
		if (mode)
			SaveSettings();
		ui::TextWrapped("The hotkey, or the buttons below, fit or restore one actor. A restored actor keeps the original hair.");
		ui::Separator();
		ui::Text("Target: %s", target ? target->GetDisplayFullName() : "(nobody, look at someone before opening the menu)");
		if (ui::Button("Fit hair") && target)
			Queue(g_target, Action::kFit, false);
		ui::SameLine();
		if (ui::Button("Restore original") && target)
			Queue(g_target, Action::kUndo, false);
		ui::SameLine();
		if (ui::Button("Target: me") && player)
			g_target = player->GetHandle();

		ui::Separator();
		auto& f = g_settings.fit;
		bool  changed = ui::SliderFloat("Gap to the body", &f.margin, 0.f, 2.f, "%.2f");
		changed |= ui::SliderFloat("Hair thickness kept", &f.thick, 0.f, 1.f, "%.2f");
		changed |= ui::SliderFloat("Maximum thickness", &f.maxThick, 0.5f, 8.f, "%.1f");
		changed |= ui::SliderFloat("Fall back below the chest", &f.fall, 0.f, 1.5f, "%.2f");
		changed |= ui::SliderFloat("Follow the upper chest", &f.sag, 0.f, 1.f, "%.2f");
		changed |= ui::SliderFloat("Pull in hair at the sides", &f.hug, 0.f, 1.f, "%.2f");
		changed |= ui::SliderFloat("Glide over outfit folds", &f.smooth, 0.5f, 5.f, "%.1f");
		changed |= ui::SliderFloat("Press onto the body", &g_settings.fit.snug, 0.f, 1.f, "%.2f");
		changed |= ui::SliderFloat("Closer on outfits", &g_settings.dressed, 0.f, 1.f, "%.2f");
		changed |= ui::SliderFloat("Closer on bare skin", &g_settings.bare, 0.f, 1.f, "%.2f");
		if (ui::Button("Defaults")) {
			f = {};
			g_settings.dressed = g_settings.bare = 1.f;
			changed = true;
		}
		ui::SameLine();
		if (ui::Button("Save settings"))
			SaveSettings();
		if (changed)
			++g_revision;  // everyone else follows once the menu is closed
		if (changed && target)
			Queue(g_target, Action::kFit, false);

		ui::Separator();
		ui::Text("Hotkey (fit / undo): DirectInput code 0x%02X", g_settings.hotkey);
		ui::SameLine();
		if (ui::Button(g_waitKey ? "Press a key (Esc = cancel)" : "Change"))
			g_waitKey = !g_waitKey;

		ui::Separator();
		if (std::unique_lock lock(g_lock, std::try_to_lock); lock) {
			ui::TextWrapped("%s", g_report.c_str());
			ui::Text("Actors with fitted hair: %d, left alone: %d", static_cast<int>(g_states.size()), static_cast<int>(g_excluded.size()));
			if (const auto it = target ? g_states.find(target->GetFormID()) : g_states.end(); it != g_states.end())
				for (const auto& s : it->second)
					if (s.fitted)
						ui::Text("%s: %s", s.geometry->name.c_str(), StillApplied(s) ? "fit still in place" : "the game has overwritten the fit");
		}
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kPostLoad:
			if (GetMenuFrameworkModule()) {
				SKSEMenuFramework::SetSection("Dynamic Static Long Hair");
				SKSEMenuFramework::AddSectionItem("Hair fit", RenderMenu);
				SKSEMenuFramework::AddEvent(OnMenuEvent, 0);
				SKSEMenuFramework::AddInputEvent(OnMenuInput);
				logger::info("menu registered");
			} else
				logger::info("SKSE Menu Framework not found, hotkey only");
			break;
		case SKSE::MessagingInterface::kInputLoaded:
			if (const auto devices = RE::BSInputDeviceManager::GetSingleton())
				devices->AddEventSink(InputSink::Get());
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			{
				std::scoped_lock lock(g_lock);
				g_states.clear();
				g_target = {};
				break;
			}
		default:
			break;
		}
	}
}

SKSEPluginInfo(
	.Version = REL::Version{ 0, 7, 0, 0 },
	.Name = "DynamicStaticLongHairOverBreast"sv,
	.Author = "CorpseK"sv,
	.RuntimeCompatibility = SKSE::VersionIndependence::AddressLibrary)

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	logger::info("DynamicStaticLongHairOverBreast loaded (game {})", REL::Module::get().version().string());
	LoadSettings();

	REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_PlayerCharacter[0] };
	// VR has two more virtuals before Update
	PlayerUpdate::func = vtbl.write_vfunc(REL::Module::IsVR() ? 0xAF : 0xAD, PlayerUpdate::thunk);

	const auto serialization = SKSE::GetSerializationInterface();
	serialization->SetUniqueID(kSerializationID);
	serialization->SetSaveCallback(OnSave);
	serialization->SetLoadCallback(OnLoad);
	serialization->SetRevertCallback(OnRevert);

	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}
