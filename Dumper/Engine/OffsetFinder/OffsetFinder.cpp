#include "OffsetFinder.h"

#include <chrono>
#include <optional>
#include <thread>
#include <cctype>

#include "../Unreal/ObjectArray.h"

std::unordered_map<std::string, uintptr_t> OffsetFinder::FindStaticOffsets(const std::vector<std::string>& ClassNames)
{
	// A game holds a handful of worlds (game, preview, streaming); far fewer than this.
	constexpr size_t kMaxInstancesPerClass = 64;

	// Rewritten slots (a "current world" for logging, say) show it within this long once the game runs.
	constexpr int32 kVolatileWatchMs = 50;

	// Only the first few candidates of a class are logged.
	constexpr size_t kMaxLoggedCandidates = 8;

	struct FStaticSlot
	{
		/// @brief Address of the slot in the module.
		uintptr_t Address = 0;

		/// @brief The instance the slot held when scanned.
		uintptr_t Instance = 0;

		/// @brief Times code computes or accesses the slot's address.
		size_t CodeRefs = 0;

		/// @brief Whether the slot stopped holding Instance while the game ran.
		bool bVolatile = false;
	};

	std::unordered_map<std::string, uintptr_t> FoundOffsets;

	if (ClassNames.empty())
		return FoundOffsets;

	const bool bWantsWorld = std::find(ClassNames.begin(), ClassNames.end(), "World") != ClassNames.end();

	// Worlds are told apart through the engine's viewport, so engines are gathered even when not requested.
	std::vector<std::string> SearchNames = ClassNames;
	if (bWantsWorld && std::find(SearchNames.begin(), SearchNames.end(), "Engine") == SearchNames.end())
		SearchNames.push_back("Engine");

	std::vector<std::pair<std::string, UEClass>> Classes;
	Classes.reserve(SearchNames.size());
	for (const std::string& Name : SearchNames)
	{
		const UEClass Class = ObjectArray::FindClassFast(Name);
		if (Class)
			Classes.emplace_back(Name, Class);
		else
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "FindStaticOffsets: Class '{}' not found.\n", Name);
	}

	// Every live instance, since the one a global holds need not come first in the object array.
	std::unordered_map<std::string, std::vector<uintptr_t>> Instances;
	{
		std::vector<std::vector<uintptr_t>*> Lists;
		Lists.reserve(Classes.size());
		for (const auto& [Name, Class] : Classes)
			Lists.push_back(&Instances[Name]);

		// The walk UEObject::IsA does, from a class already read.
		const auto IsClassOrChildOf = [](UEClass Class, const UEClass& Base) -> bool
		{
			for (; Class; Class = Class.GetSuper().Cast<UEClass>())
			{
				if (Class == Base)
					return true;
			}

			return false;
		};

		// Many objects share a class, so each class's IsA answer is computed once.
		std::vector<std::unordered_map<const void*, bool>> IsAByClass(Classes.size());

		const int32 MaxNumObjectsConsidered = ObjectArray::Num();
		int32 NumObjectsConsidered          = 0;

		for (UEObject Obj : ObjectArray())
		{
			if (NumObjectsConsidered++ >= MaxNumObjectsConsidered)
				break;

			const UEClass ObjClass = Obj.GetClass();
			if (!ObjClass)
				continue;

			// Flags are read only for a match, as most objects match no class.
			std::optional<bool> bIsCDO;

			for (size_t i = 0; i < Classes.size(); i++)
			{
				if (Lists[i]->size() >= kMaxInstancesPerClass)
					continue;

				const auto [It, bInserted] = IsAByClass[i].try_emplace(ObjClass.GetAddress(), false);
				if (bInserted)
					It->second = IsClassOrChildOf(ObjClass, Classes[i].second);

				if (!It->second)
					continue;

				if (!bIsCDO)
					bIsCDO = Obj.HasAnyFlags(EObjectFlags::ClassDefaultObject);

				if (!*bIsCDO)
					Lists[i]->push_back(reinterpret_cast<uintptr_t>(Obj.GetAddress()));
			}
		}
	}

	// GWorld holds the viewport's world while a game runs, so when that world is known no other is accepted.
	uintptr_t ViewportWorld = 0;
	if (bWantsWorld)
	{
		const auto FindListedClass = [&Classes](const char* Name) -> UEClass
		{
			for (const auto& [ListedName, Class] : Classes)
			{
				if (ListedName == Name)
					return Class;
			}

			return UEClass();
		};

		const UEClass EngineClass   = FindListedClass("Engine");
		const UEClass WorldClass    = FindListedClass("World");
		const UEClass ViewportClass = EngineClass ? ObjectArray::FindClassFast("GameViewportClient") : UEClass();

		if (EngineClass && ViewportClass)
		{
			const UEProperty ViewportMember = EngineClass.FindMember("GameViewport", EClassCastFlags::ObjectProperty);
			const UEProperty WorldMember    = ViewportClass.FindMember("World", EClassCastFlags::ObjectProperty);

			const auto ReadObjectMember = [](uintptr_t Owner, const UEProperty& Member) -> uintptr_t
			{
				if (Owner == 0 || !Member)
					return 0;

				const uintptr_t Field = Owner + static_cast<uintptr_t>(Member.GetOffset());
				return MD7::Globals::GMemory->IsAddressReadable(Field) ? MD7::Globals::GMemory->Read<uintptr_t>(Field) : 0;
			};

			for (const uintptr_t Engine : Instances["Engine"])
			{
				ViewportWorld = ReadObjectMember(ReadObjectMember(Engine, ViewportMember), WorldMember);
				if (ViewportWorld != 0)
					break;
			}
		}

		std::vector<uintptr_t>& Worlds = Instances["World"];

		// A world past the instance cap is not listed, so an unlisted one is checked directly.
		const bool bIsWorld = ViewportWorld != 0
		                      && (std::find(Worlds.begin(), Worlds.end(), ViewportWorld) != Worlds.end()
		                          || UEObject(reinterpret_cast<void*>(ViewportWorld)).IsA(WorldClass));

		if (bIsWorld)
			Worlds.assign(1, ViewportWorld);
		else
			ViewportWorld = 0;
	}

	for (const std::string& Name : ClassNames)
	{
		if (Name == "World" && ViewportWorld != 0)
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "FindStaticOffsets: Found 'World' instance via GEngine->GameViewport->World at 0x{:X}.\n", ViewportWorld);
		else
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "FindStaticOffsets: {} live '{}' instance(s).\n", Instances[Name].size(), Name);
	}

	const ModuleInfo ModInfo = MD7::Globals::GMemory->GetUnrealModule();

	// One combined scan for every instance address instead of one full-module scan per class.
	std::vector<uintptr_t> Needles;
	for (const std::string& Name : ClassNames)
		Needles.insert(Needles.end(), Instances[Name].begin(), Instances[Name].end());

	std::unordered_map<uintptr_t, std::vector<uintptr_t>> AllResults;
	ModInfo.ForEachSegment([&Needles, &AllResults](const MemRegionInfo& Region) -> bool
	{
		if (!Needles.empty() && Region.IsReadable() && !Region.IsExecutable())
		{
			std::unordered_map<uintptr_t, std::vector<uintptr_t>> SegmentResults = MD7::Globals::GMemory->FindAllAlignedValuesInRangeMulti(
			    Needles,
			    sizeof(uintptr_t),
			    Region.GetStart(),
			    Region.GetSize());

			for (auto& [Addr, Hits] : SegmentResults)
			{
				std::vector<uintptr_t>& Merged = AllResults[Addr];
				Merged.insert(Merged.end(), Hits.begin(), Hits.end());
			}
		}

		// Don't stop at the first match: different classes' needles can live in different segments.
		return false;
	});

	std::unordered_map<std::string, std::vector<FStaticSlot>> SlotsByName;

	for (const std::string& Name : ClassNames)
	{
		const std::vector<uintptr_t>& Targets = Instances[Name];
		std::vector<FStaticSlot>& Slots       = SlotsByName[Name];

		for (const uintptr_t Instance : Targets)
		{
			if (const auto It = AllResults.find(Instance); It != AllResults.end())
			{
				for (const uintptr_t Address : It->second)
					Slots.push_back({.Address = Address, .Instance = Instance});
			}
		}

		// Encrypted slot fallback: retry by decrypting each candidate instead of comparing it raw.
		// Skipped when the hook is still the identity default - decrypt(Val) == Val there, so this
		// would just re-scan the whole module for free, finding nothing the first pass didn't.
		if (Slots.empty() && !Targets.empty() && (Name == "Engine" || Name == "World"))
		{
			const FDecryptFn<uintptr_t>& Decrypt = (Name == "Engine")
			                                            ? MD7::Globals::GDecryptCallbacks.Statics.GEngine
			                                            : MD7::Globals::GDecryptCallbacks.Statics.GWorld;

			using FDecryptFnPtr            = uintptr_t (*)(const FDecryptContext<uintptr_t>&);
			const FDecryptFnPtr* AsPlainFn = Decrypt.target<FDecryptFnPtr>();
			const bool bHasRealDecrypt     = !AsPlainFn || *AsPlainFn != &DecryptIdentity<uintptr_t>;

			if (bHasRealDecrypt)
			{
				ModInfo.ForEachSegment([&Decrypt, &Slots, &Targets](const MemRegionInfo& Region) -> bool
				{
					if (!Region.IsReadable() || Region.IsExecutable())
						return false;

					constexpr size_t ChunkBytes = 4u * 1024u * 1024u;
					std::vector<uint8_t> Buffer;
					uintptr_t Cur        = Region.GetStart();
					const uintptr_t End  = Region.GetStart() + Region.GetSize();

					while (Cur + sizeof(uintptr_t) <= End)
					{
						const size_t ChunkSize = std::min(static_cast<size_t>(End - Cur), ChunkBytes);
						Buffer.resize(ChunkSize);

						if (MD7::Globals::GMemory->ReadBytes(Cur, Buffer.data(), ChunkSize))
						{
							for (size_t Off = 0; Off + sizeof(uintptr_t) <= ChunkSize; Off += sizeof(uintptr_t))
							{
								uintptr_t Raw;
								std::memcpy(&Raw, Buffer.data() + Off, sizeof(uintptr_t));

								const uintptr_t Value = Decrypt({.Address = Cur + Off, .RawValue = Raw});
								if (Value != 0 && std::find(Targets.begin(), Targets.end(), Value) != Targets.end())
								{
									Slots.push_back({.Address = Cur + Off, .Instance = Value});
									return true;
								}
							}
						}
						Cur += ChunkSize;
					}
					return false;
				});
			}

			if (!Slots.empty())
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "FindStaticOffsets: Found an encrypted candidate for '{}' via decryption.\n", Name);
		}

		if (CountCodeReferences)
		{
			for (FStaticSlot& Slot : Slots)
				Slot.CodeRefs = CountCodeReferences(Slot.Address);
		}
	}

	// A global keeps its value while the game runs; a slot the game rewrites (e.g. GActiveLogWorld) does not.
	// Watched only where there is a choice, with the game resumed once for all of them, since a frozen process can't show the change.
	std::vector<FStaticSlot*> Watched;
	for (auto& [Name, Slots] : SlotsByName)
	{
		if (Slots.size() > 1)
		{
			for (FStaticSlot& Slot : Slots)
				Watched.push_back(&Slot);
		}
	}

	if (!Watched.empty())
	{
		const bool bWasSuspended = MD7::Globals::GMemory->IsTargetSuspended();
		if (bWasSuspended)
			MD7::Globals::GMemory->ResumeTarget();

		for (int32 Ms = 0; Ms < kVolatileWatchMs; Ms++)
		{
			for (FStaticSlot* Slot : Watched)
			{
				if (!Slot->bVolatile && MD7::Globals::GMemory->Read<uintptr_t>(Slot->Address) != Slot->Instance)
					Slot->bVolatile = true;
			}

			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}

		if (bWasSuspended)
			MD7::Globals::GMemory->SuspendTarget();
	}

	for (const std::string& Name : ClassNames)
	{
		std::vector<FStaticSlot>& Slots = SlotsByName[Name];

		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "FindStaticOffsets: Found {} candidate(s) for '{}'.\n", Slots.size(), Name);

		for (size_t i = 0; i < Slots.size() && i < kMaxLoggedCandidates; i++)
		{
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "FindStaticOffsets:   0x{:X} -> 0x{:X}{}{}\n",
			                               ModInfo.AddressToOffset(Slots[i].Address), Slots[i].Instance,
			                               CountCodeReferences ? fmt::format(", {} code reference(s)", Slots[i].CodeRefs) : "",
			                               Slots[i].bVolatile ? ", changed while the game ran" : "");
		}

		if (Slots.empty())
			continue;

		// Stable slots first, then the most code references, then the lowest address.
		std::sort(Slots.begin(), Slots.end(), [](const FStaticSlot& A, const FStaticSlot& B)
		{
			if (A.bVolatile != B.bVolatile)
				return !A.bVolatile;
			if (A.CodeRefs != B.CodeRefs)
				return A.CodeRefs > B.CodeRefs;
			return A.Address < B.Address;
		});

		const FStaticSlot& Best = Slots[0];
		if (Best.bVolatile)
		{
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "FindStaticOffsets: Every candidate for '{}' changed while the game ran.\n", Name);
			continue;
		}

		// Of two stable slots the lower is taken, as before; among more, only one the code uses most is trusted.
		const size_t NumStable = static_cast<size_t>(std::count_if(Slots.begin(), Slots.end(), [](const FStaticSlot& Slot) { return !Slot.bVolatile; }));
		if (NumStable > 2 && Best.CodeRefs == Slots[1].CodeRefs)
		{
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "FindStaticOffsets: {} candidates for '{}' and no single one the code uses most.\n", NumStable, Name);
			continue;
		}

		// The slot's address converts straight to a module offset.
		const uintptr_t Offset = ModInfo.AddressToOffset(Best.Address);
		FoundOffsets[Name]     = Offset;
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "FindStaticOffsets: '{}' offset at 0x{:X}.\n", Name, Offset);
	}

	return FoundOffsets;
}
