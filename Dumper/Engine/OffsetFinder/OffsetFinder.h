#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "../../Settings.h"

#include "../../Memory/IMemory.h"
#include "../../Utils/Logger.h"
#include "../Unreal/NameArray.h"
#include "DecryptCallbacks.h"


namespace OffsetFinder
{
	constexpr int32_t OffsetNotFound = -1;
	/// @brief Size of a bare UObject: the lower bound when searching a type derived from it.
	constexpr int32_t DefaultUObjectSize = sizeof(void*) == 4 ? 0x18 : 0x28;
	/// @brief Upper bound suited to the small UE structs; a larger type has to pass its own.
	constexpr int32_t DefaultMaxOffsetScan = 0x1A0;

	/// @brief Counts the code sites that access a global's address. Set while a code index is loaded, empty otherwise.
	inline std::function<size_t(uintptr_t Address)> CountCodeReferences;

	/*
	 * DecryptFn, when set, is applied to each probed value. A field whose value is encrypted in
	 * memory never matches the expected one otherwise, so the offset is simply never found.
	 */
	template <int Alignement = 4, typename T>
	int32_t FindOffset(const std::vector<std::pair<void*, T>>& ObjectValuePair, int MinOffset, int MaxOffset, const FDecryptFn<T>& DecryptFn = {})
	{
		for (size_t i = 0; i < ObjectValuePair.size(); i++)
		{
			if (ObjectValuePair[i].first == nullptr)
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "FindOffset is skipping ObjectValuePair[{}] because .first is nullptr.\n", i);
		}

		// The scan steps by the member's alignment, so it has to start on it too; an unaligned start never reaches the member.
		int HighestFoundOffset = (MinOffset + Alignement - 1) / Alignement * Alignement;
		bool bFoundOffset      = false;

		for (int i = 0; i < int(ObjectValuePair.size()); i++)
		{
			if (ObjectValuePair[i].first == nullptr)
				continue;

			for (int j = HighestFoundOffset; j < MaxOffset; j += Alignement)
			{
				const uintptr_t ProbeAddr = reinterpret_cast<uintptr_t>(ObjectValuePair[i].first) + j;
				T TypedValueAtOffset      = MD7::Globals::GMemory->Read<T>(ProbeAddr);
				if (DecryptFn)
					TypedValueAtOffset = DecryptFn({.Address = ProbeAddr, .RawValue = TypedValueAtOffset});

				if (TypedValueAtOffset == ObjectValuePair[i].second && j >= HighestFoundOffset)
				{
					bFoundOffset = true;

					if (j > HighestFoundOffset)
					{
						// -1, not 0: earlier entries need re-verifying at the raised offset too,
						// and the loop's own i++ turns -1 into 0 for the next iteration.
						HighestFoundOffset = j;
						i                  = -1;
					}
					j = MaxOffset;
				}
			}
		}

		if (!bFoundOffset)
			return OffsetNotFound;

		// Raising the offset above re-checks the entries before it, but an entry with no match at
		// or above the final offset is skipped without ever contradicting it - so one entry
		// matching somewhere could carry the result on its own. Confirm all of them agree.
		for (const std::pair<void*, T>& Pair : ObjectValuePair)
		{
			if (Pair.first == nullptr)
				continue;

			const uintptr_t ProbeAddr = reinterpret_cast<uintptr_t>(Pair.first) + HighestFoundOffset;
			T TypedValueAtOffset      = MD7::Globals::GMemory->Read<T>(ProbeAddr);
			if (DecryptFn)
				TypedValueAtOffset = DecryptFn({.Address = ProbeAddr, .RawValue = TypedValueAtOffset});

			if (!(TypedValueAtOffset == Pair.second))
				return OffsetNotFound;
		}

		return HighestFoundOffset;
	}

	/// @brief Adapts a pointer hook to the void* value type FindOffset takes for pointer fields.
	inline FDecryptFn<void*> AsPointerDecrypt(const FDecryptFn<uintptr_t>& DecryptFn)
	{
		return [DecryptFn](const FDecryptContext<void*>& Context) -> void*
		{
			return reinterpret_cast<void*>(DecryptFn({.Address = Context.Address, .RawValue = reinterpret_cast<uintptr_t>(Context.RawValue)}));
		};
	}

	template <int Alignement = 4, typename T>
	int32_t FindOffsetByScore(const std::vector<std::pair<void*, T>>& ObjectValuePair, int32_t MinOffset, int32_t MaxOffset, int32_t* OutScore = nullptr, int32_t* OutTotalConsidered = nullptr, const std::vector<int32_t>& ExcludeOffsets = {}, const FDecryptFn<T>& DecryptFn = {})
	{
		int32_t TotalConsidered = 0;
		for (const auto& Entry : ObjectValuePair)
			if (Entry.first)
				TotalConsidered++;

		int32_t BestOffset = OffsetNotFound;
		int32_t BestScore  = 0;

		for (int32_t Off = (MinOffset + Alignement - 1) / Alignement * Alignement; Off < MaxOffset; Off += Alignement)
		{
			if (std::find(ExcludeOffsets.begin(), ExcludeOffsets.end(), Off) != ExcludeOffsets.end())
				continue;

			int32_t Score = 0;
			for (const auto& [Ptr, Expected] : ObjectValuePair)
			{
				if (!Ptr)
					continue;

				const uintptr_t ProbeAddr = reinterpret_cast<uintptr_t>(Ptr) + Off;
				T TypedValueAtOffset      = MD7::Globals::GMemory->Read<T>(ProbeAddr);
				if (DecryptFn)
					TypedValueAtOffset = DecryptFn({.Address = ProbeAddr, .RawValue = TypedValueAtOffset});

				if (TypedValueAtOffset == Expected)
					Score++;
			}

			if (Score > BestScore)
			{
				BestScore  = Score;
				BestOffset = Off;
			}
		}

		if (OutScore)
			*OutScore = BestScore;
		if (OutTotalConsidered)
			*OutTotalConsidered = TotalConsidered;

		return BestScore > 0 ? BestOffset : OffsetNotFound;
	}

	template <typename T>
	std::string HexOf(const T& Value)
	{
		static_assert(sizeof(T) <= sizeof(uint64_t), "HexOf only supports values up to 8 bytes.");
		uint64_t Raw = 0;
		memcpy(&Raw, &Value, sizeof(T));
		return fmt::format("0x{:0{}X}", Raw, sizeof(T) * 2);
	}

	template <typename T, int Alignement = alignof(T)>
	void DumpOffsetCandidates(const std::vector<std::pair<void*, T>>& ObjectValuePair, int32_t MinOffset, int32_t MaxOffset, const std::string& Tag, const FDecryptFn<T>& DecryptFn = {})
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "[OffsetDump:{}] Scanning [0x{:X}, 0x{:X}) step 0x{:X} across {} entrie(s)\n", Tag, MinOffset, MaxOffset, Alignement, ObjectValuePair.size());

		const auto ReadProbe = [&DecryptFn](void* Ptr, int32_t Off) -> T
		{
			const uintptr_t ProbeAddr = reinterpret_cast<uintptr_t>(Ptr) + Off;
			T Value                   = MD7::Globals::GMemory->Read<T>(ProbeAddr);
			return DecryptFn ? DecryptFn({.Address = ProbeAddr, .RawValue = Value}) : Value;
		};

		std::vector<std::vector<int32_t>> PerEntryMatches(ObjectValuePair.size());

		for (size_t i = 0; i < ObjectValuePair.size(); i++)
		{
			void* Ptr = ObjectValuePair[i].first;

			if (!Ptr)
			{
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "[OffsetDump:{}] Entry {} has a null pointer, skipping\n", Tag, i);
				continue;
			}

			const T& Expected = ObjectValuePair[i].second;

			for (int32_t Off = MinOffset; Off < MaxOffset; Off += Alignement)
			{
				if (ReadProbe(Ptr, Off) == Expected)
					PerEntryMatches[i].push_back(Off);
			}

			std::string MatchList;
			for (int32_t Off : PerEntryMatches[i])
				MatchList += fmt::format("0x{:X} ", Off);

			MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "[OffsetDump:{}] Entry {} (obj=0x{:X}, expects {}) matches at: {}\n", Tag, i, reinterpret_cast<uintptr_t>(Ptr), HexOf(Expected), MatchList.empty() ? "(none)" : MatchList);
		}

		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "[OffsetDump:{}] Per-offset table (value @ offset, * marks a match):\n", Tag);
		for (int32_t Off = MinOffset; Off < MaxOffset; Off += Alignement)
		{
			std::string Row = fmt::format("[OffsetDump:{}]   0x{:X}:", Tag, Off);
			bool bAllMatch  = true;

			for (size_t i = 0; i < ObjectValuePair.size(); i++)
			{
				void* Ptr = ObjectValuePair[i].first;
				if (!Ptr)
					continue;

				const bool bMatches = std::find(PerEntryMatches[i].begin(), PerEntryMatches[i].end(), Off) != PerEntryMatches[i].end();
				bAllMatch           = bAllMatch && bMatches;

				const T ValueAtOff  = ReadProbe(Ptr, Off);
				Row                += fmt::format("  [{}]={}{}", i, HexOf(ValueAtOff), bMatches ? "*" : " ");
			}

			MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "{}{}\n", Row, bAllMatch ? "  <-- ALL MATCH" : "");
		}

		std::vector<int32_t> Consensus;
		for (int32_t Off = MinOffset; Off < MaxOffset; Off += Alignement)
		{
			bool bAllMatch = true;
			for (size_t i = 0; i < ObjectValuePair.size(); i++)
			{
				if (!ObjectValuePair[i].first)
					continue;

				if (std::find(PerEntryMatches[i].begin(), PerEntryMatches[i].end(), Off) == PerEntryMatches[i].end())
				{
					bAllMatch = false;
					break;
				}
			}
			if (bAllMatch)
				Consensus.push_back(Off);
		}

		std::string ConsensusList;
		for (int32_t Off : Consensus)
			ConsensusList += fmt::format("0x{:X} ", Off);

		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "[OffsetDump:{}] Consensus (every entry matches simultaneously): {}\n", Tag, ConsensusList.empty() ? "(none)" : ConsensusList);
	}

	template <bool bCheckForVft = true>
	int32_t GetValidPointerOffset(const void* PtrObjA, const void* PtrObjB, int32_t StartingOffset, int32_t MaxOffset, bool bNeedsToBeInModuleMemory = false, const FDecryptFn<uintptr_t>& DecryptFn = {})
	{
		const uint8_t* ObjA = static_cast<const uint8_t*>(PtrObjA);
		const uint8_t* ObjB = static_cast<const uint8_t*>(PtrObjB);

		if (!MD7::Globals::GMemory->IsAddressReadable(reinterpret_cast<uintptr_t>(ObjA)) || !MD7::Globals::GMemory->IsAddressReadable(reinterpret_cast<uintptr_t>(ObjB)))
			return OffsetNotFound;

		for (int j = StartingOffset; j <= MaxOffset; j += sizeof(void*))
		{
			const uintptr_t AddrA = reinterpret_cast<uintptr_t>(ObjA) + j;
			const uintptr_t AddrB = reinterpret_cast<uintptr_t>(ObjB) + j;
			const uintptr_t ValA  = DecryptFn ? DecryptFn({.Address = AddrA, .RawValue = MD7::Globals::GMemory->Read<uintptr_t>(AddrA)}) : MD7::Globals::GMemory->Read<uintptr_t>(AddrA);
			const uintptr_t ValB  = DecryptFn ? DecryptFn({.Address = AddrB, .RawValue = MD7::Globals::GMemory->Read<uintptr_t>(AddrB)}) : MD7::Globals::GMemory->Read<uintptr_t>(AddrB);
			const bool bIsAValid  = MD7::Globals::GMemory->IsAddressReadable(ValA) && (bCheckForVft ? MD7::Globals::GMemory->IsAddressReadable(MD7::Globals::GMemory->Read<uintptr_t>(ValA)) : true);
			const bool bIsBValid  = MD7::Globals::GMemory->IsAddressReadable(ValB) && (bCheckForVft ? MD7::Globals::GMemory->IsAddressReadable(MD7::Globals::GMemory->Read<uintptr_t>(ValB)) : true);

			if (bNeedsToBeInModuleMemory)
			{
				ModuleInfo ModInfo = MD7::Globals::GMemory->GetUnrealModule();
				if (!ModInfo.Contains(ValA) || !ModInfo.Contains(ValB))
					continue;
			}

			if (bIsAValid && bIsBValid)
				return j;
		}

		return OffsetNotFound;
	}

	// Finds the exec-function registered with a UFunction whose name matches RefStr.
	// Locates the (string_ptr, func_ptr) registration pair written by FNativeFunctionRegistrar
	// by using platform bulk-scanners instead of a linear sweep, which is critical for performance
	// on mobile where each MD7::Globals::GMemory read is a syscall.
	template <typename Type = const char*>
	void* FindUnrealExecFunctionByString(Type RefStr)
	{
		if (!MD7::Globals::GMemory)
			return nullptr;

		ModuleInfo ModuleInfo = MD7::Globals::GMemory->GetUnrealModule();

		uintptr_t StringAddr = MD7::Globals::GMemory->FindByStringInRange(RefStr, ModuleInfo.GetBase(), ModuleInfo.GetSize());
		if (!StringAddr)
			return nullptr;

		// Step 2: search data sections for a pointer holding that string's address.
		uintptr_t PtrSlot = MD7::Globals::GMemory->FindAlignedValueInRange(StringAddr, sizeof(uintptr_t), ModuleInfo.GetBase(), ModuleInfo.GetSize());
		if (PtrSlot == 0)
			return nullptr;

		// Step 3: exec function pointer immediately follows the string pointer in the table.
		const uintptr_t ExecFuncAddr = MD7::Globals::GMemory->Read<uintptr_t>(PtrSlot + sizeof(void*));

		if (!MD7::Globals::GMemory->IsAddressReadable(ExecFuncAddr))
			return nullptr;

		return reinterpret_cast<void*>(ExecFuncAddr);
	}

	// IsPotentialValidOffset rules out offsets that structurally can't hold UObject::Name/FField::Name
	// (e.g. it can't be at the same offset as UObject::Class); remaining offsets are then narrowed
	// down by the comparison-index/average-value heuristics below, ideally to just one.
	template <typename IteratorType>
	int32_t FindNameOffsetForSomeClass(std::function<bool(int32_t Value)> IsPotentialValidOffset, IteratorType DataSetStartIterator, IteratorType DataSetEndIterator, int32_t MaxScanOffset, int MaxIteration = 0)
	{
		struct ValueInfo
		{
			int32_t Offset;
			int32_t NumNamesWithLowCmpIdx = 0x0;
			uint64_t TotalValue           = 0x0;
			bool bIsValidCmpIdxRange      = true;
		};

		std::vector<ValueInfo> PossibleOffsets;

		constexpr auto MaxAllowedComparisonIndexValue        = 0x4000000;
		constexpr auto MaxAllowedAverageComparisonIndexValue = MaxAllowedComparisonIndexValue / 2;
		constexpr auto MinAllowedAverageComparisonIndexValue = 0x280;
		constexpr auto LowComparisonIndexUpperCap            = 0x10;

		// A flat count doesn't scale with object population: on a 300k-object game, the real
		// Name offset legitimately has hundreds of low-cmp-idx hits (common UI/pooled objects),
		// while wrong offsets sit two orders of magnitude higher as a fraction of the population.
		constexpr double MaxAllowedNamesWithLowCmpIdxRatio = 0.01;

		for (int i = sizeof(void*); i <= MaxScanOffset; i += 0x4)
		{
			if (!IsPotentialValidOffset(i))
				continue;

			PossibleOffsets.push_back(ValueInfo{i});
		}

		auto GetDataAtOffsetAsInt = [](const void* Ptr, int32_t Offset) -> uint32_t
		{
			const uintptr_t Addr = reinterpret_cast<uintptr_t>(Ptr) + Offset;
			return static_cast<uint32_t>(MD7::Globals::GDecryptCallbacks.FName.CompIdx({.Address = Addr, .RawValue = static_cast<int32>(MD7::Globals::GMemory->Read<uint32_t>(Addr))}));
		};

		const IteratorType VerifyStartIt = DataSetStartIterator;

		int NumObjectsConsidered = 0;

		for (; DataSetStartIterator != DataSetEndIterator; ++DataSetStartIterator)
		{
			if (NumObjectsConsidered++ >= MaxIteration)
				break;

			constexpr auto SmallPageSize = 0x1000;
			const auto MaxAccessedSizeInUObject = MaxScanOffset + static_cast<int32_t>(sizeof(uint32_t));

			// Object allocations are page-aligned in both size and base, and UObject's real size
			// isn't known yet (that's what this offset search is for) - so an object within
			// MaxAccessedSizeInUObject of a page boundary might read past its actual allocation.
			const void* CurrentObjectOrField = (*DataSetStartIterator).GetAddress();
			if (!CurrentObjectOrField)
				continue;

			const bool bIsGoingPastPageBounds = (reinterpret_cast<const uintptr_t>(CurrentObjectOrField) & (SmallPageSize - 1)) > (SmallPageSize - MaxAccessedSizeInUObject);
			if (bIsGoingPastPageBounds)
				continue;

			for (ValueInfo& Info : PossibleOffsets)
			{
				const uint32_t ValueAtOffset = GetDataAtOffsetAsInt(CurrentObjectOrField, Info.Offset);

				Info.TotalValue            += ValueAtOffset;
				Info.bIsValidCmpIdxRange    = Info.bIsValidCmpIdxRange && ValueAtOffset < MaxAllowedComparisonIndexValue;
				Info.NumNamesWithLowCmpIdx += (ValueAtOffset <= LowComparisonIndexUpperCap);
			}
		}

		std::vector<int32_t> ValidOffsets;
		for (const ValueInfo& Info : PossibleOffsets)
		{
			const auto AverageValue = (Info.TotalValue / NumObjectsConsidered);
			const bool bPassed      = Info.bIsValidCmpIdxRange && Info.NumNamesWithLowCmpIdx <= (NumObjectsConsidered * MaxAllowedNamesWithLowCmpIdxRatio) && AverageValue >= MinAllowedAverageComparisonIndexValue && AverageValue <= MaxAllowedAverageComparisonIndexValue;

			if (bPassed)
				ValidOffsets.push_back(Info.Offset);
		}

		if (ValidOffsets.empty())
		{
			for (const ValueInfo& Info : PossibleOffsets)
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "FindNameOffsetForSomeClass: 0x{:X} avg={} lowCmpIdx={} validRange={}\n",
				                                Info.Offset, Info.TotalValue / NumObjectsConsidered, Info.NumNamesWithLowCmpIdx, Info.bIsValidCmpIdxRange);
			return -1;
		}

		if (ValidOffsets.size() == 1)
			return ValidOffsets[0];

		auto ScoreOffset = [&](int32_t Off) -> int32_t
		{
			int32_t Score   = 0;
			int32_t Checked = 0;
			for (auto It = VerifyStartIt; It != DataSetEndIterator && Checked < 20; ++It, ++Checked)
			{
				const void* Addr        = (*It).GetAddress();
				const uintptr_t CmpAddr = reinterpret_cast<uintptr_t>(Addr) + Off;
				const int32_t CmpIdx    = MD7::Globals::GDecryptCallbacks.FName.CompIdx({.Address = CmpAddr, .RawValue = MD7::Globals::GMemory->Read<int32_t>(CmpAddr)});
				if (CmpIdx <= 0)
					continue;
				const std::string Name = NameArray::GetNameEntry(CmpIdx).GetString();
				const bool bValid      = !Name.empty() && Name.size() <= MD7::Globals::GSettings.General.MaxFNameLen && std::all_of(Name.begin(), Name.end(), [](char C)
                { return C >= 0x20 && C <= 0x7E; });
				if (bValid)
					Score++;
			}
			return Score;
		};

		int32_t BestOffset = ValidOffsets[0];
		int32_t BestScore  = ScoreOffset(BestOffset);

		for (int32_t i = 1; i < static_cast<int32_t>(ValidOffsets.size()); i++)
		{
			const int32_t Off   = ValidOffsets[i];
			const int32_t Score = ScoreOffset(Off);

			if (Score > BestScore)
			{
				BestOffset = Off;
				BestScore  = Score;
			}
			else if (Off == BestOffset + 4 || Score < BestScore)
			{
				// Silent: adjacent +4 is the DisplayIndex of a case-preserving FName, or scored lower.
			}
			else
			{
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "Another [UObject/FField]::Name offset (0x{:04X}) is also considered valid.\n", Off);
			}
		}

		return BestOffset;
	}

	/**
	 * @brief Resolves each class's static instance pointer offset within the Unreal module.
	 *
	 * Every live instance is a candidate target (a world is only accepted when it is the one
	 * GEngine->GameViewport->World shows, if that is known). Slots the game rewrites while running are
	 * dropped, and the slot code accesses most wins, since the real global is referenced everywhere.
	 *
	 * @param ClassNames Names of the classes to resolve (e.g. "Engine", "World").
	 * @return Module offsets keyed by class name; a name absent from the map could not be resolved.
	 */
	std::unordered_map<std::string, uintptr_t> FindStaticOffsets(const std::vector<std::string>& ClassNames);
}
