#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../Unreal/Enums.h"

/**
 * @brief Which global name container the target uses.
 */
enum class ENamesType
{
	Array, ///< Legacy indirect array of FNameEntry pointers.
	Pool   ///< FNamePool, whose blocks hold packed FNameEntry records.
};

/**
 * @brief Offsets needed to walk the target's global name container.
 *
 * Every offset is discovered from target memory; stock engine values are never assumed.
 */
struct INamesLayout
{
	virtual ~INamesLayout() = default;

	/// @brief True when every required offset has been resolved.
	virtual bool IsValid() const = 0;
	/// @brief Which container this layout describes.
	virtual ENamesType GetType() const = 0;

protected:
	INamesLayout()                                   = default;
	INamesLayout(const INamesLayout&)                = default;
	INamesLayout(INamesLayout&&) noexcept            = default;
	INamesLayout& operator=(const INamesLayout&)     = default;
	INamesLayout& operator=(INamesLayout&&) noexcept = default;
};

/**
 * @brief Layout of a legacy indirect name array.
 *
 * Indexing is `Chunks[Idx / ElementsPerChunk][Idx % ElementsPerChunk]`, which yields
 * an FNameEntry pointer rather than an inline record.
 */
struct FNameArrayLayout : public INamesLayout
{
	/// @brief Offset of the chunk pointer array within the container.
	int32 Chunks;
	/// @brief Entries per chunk. A count, not an offset.
	int32 ElementsPerChunk;
	/// @brief Offset of the live entry count, or -1 when it could not be located.
	int32 NumElements;

	/// @brief Offsets within a single FNameEntry.
	struct
	{
		/// @brief Offset of the character data.
		int32 String;
		/// @brief Offset of the packed `(Index << 1) | bIsWide` field.
		int32 Index;

		/// @brief Returns true when the raw packed index field indicates a UTF-16 name.
		std::function<bool(int32)> GetIsWide;

		/// @brief Mask GetIsWide tests in the packed index. Optional: -1 when a custom
		/// predicate replaced it. Mirrors GetIsWide as plain data so the generated SDK can
		/// express it in source, which a std::function cannot be.
		int32 WideMask;

		/// @brief True when every required entry offset has been resolved.
		inline bool IsValid() const { return Index != -1 && String != -1; }
	} FNameEntry;

	FNameArrayLayout()
	    : Chunks(0x0),
	      ElementsPerChunk(0x4000),
	      NumElements(-1),
	      FNameEntry({-1, -1, nullptr, 0x1})
	{
	}

	inline bool IsValid() const override { return Chunks != -1 && ElementsPerChunk > 0 && FNameEntry.IsValid(); }

	inline ENamesType GetType() const override { return ENamesType::Array; }
};

/// @brief A resolved numbered-name redirect (FNamePool entry header length == 0):
/// the base entry's comparison index and the raw stored Number (0 = no suffix,
/// Number - 1 = the actual suffix).
struct FNumberedNameRedirect
{
	int32 BaseIndex = 0;
	int32 Number    = 0;
};

/**
 * @brief Layout of an FNamePool.
 *
 * An index splits into a block and a byte offset:
 * `Blocks[Idx >> BlocksBit] + (Idx & ((1 << BlocksBit) - 1)) * FNameEntry.Stride`,
 * which lands on a packed record rather than a pointer.
 */
struct FNamePoolLayout : public INamesLayout
{
	/// @brief Bits of an index that address within a block.
	int32 BlocksBit;
	/// @brief Offset of the highest allocated block index. Optional.
	int32 MaxChunkIndex;
	/// @brief Offset of the write cursor within the current block. Optional.
	int32 ByteCursor;
	/// @brief Offset of the block pointer array within the container.
	int32 Blocks;

	/// @brief Offsets within a single packed FNameEntry.
	struct
	{
		/// @brief Alignment that entry advances are rounded up to.
		int32 Stride;
		/// @brief Offset of the uint16 header holding length and flags.
		int32 Header;
		/// @brief Offset of the character data.
		int32 String;

		/// @brief Returns true when the raw FNameEntry header indicates a UTF-16 name.
		std::function<bool(uint16)> GetIsWide;
		/// @brief Extracts the name length from a raw FNameEntry header.
		std::function<int32(uint16)> GetLength;

		/// @brief Right-shift GetLength applies to the header. Optional: -1 when a custom
		/// extractor replaced it. Mirrors GetLength as plain data so the generated SDK can
		/// express it in source, which a std::function cannot be.
		int32 LengthShift;
		/// @brief Mask GetLength applies after the shift. Optional: -1 when unmasked, or a
		/// custom extractor replaced GetLength. Mirrors GetLength as plain data, like LengthShift.
		int32 LengthMask;
		/// @brief Mask GetIsWide tests in the header. Optional: -1 when a custom predicate
		/// replaced it.
		int32 WideMask;

		/// @brief Overrides the entry's byte size for advancing a walk. Default (nullptr)
		/// assumes inline characters: `String + NameLen * (bIsWide ? 2 : 1)`.
		std::function<int32(uint16 Header, int32 NameLen, bool bIsWide)> GetEntryByteSize;

		/// @brief Offset of a redirect entry's base index, the index of the entry it adds a Number to.
		/// Optional: -1 for the engine's position, the first field of the redirect record.
		int32 RedirectBaseIndex;
		/// @brief Offset of a redirect entry's Number (0 = no suffix, otherwise the suffix plus one).
		/// Optional: -1 for the engine's position, right after the base index.
		int32 RedirectNumber;
		/// @brief Alignment the allocator keeps a redirect entry's int32 fields on, padding before the
		/// entry when needed. Optional: 0 when redirects are packed like any other entry.
		int32 RedirectAlignment;

		/// @brief True when every required entry offset has been resolved.
		inline bool IsValid() const { return Stride != -1 && Header != -1 && String != -1 && GetIsWide && GetLength; }

		/// @brief Offset of a redirect entry's base index, RedirectBaseIndex or the engine's position.
		/// A 6-byte String offset is a header plus padding, so the record starts 4-aligned after it.
		inline int32 GetRedirectBaseIndexOffset() const { return RedirectBaseIndex >= 0 ? RedirectBaseIndex : String + (String == 6 ? 2 : 0); }
		/// @brief Offset of a redirect entry's Number, RedirectNumber or the engine's position.
		inline int32 GetRedirectNumberOffset() const { return RedirectNumber >= 0 ? RedirectNumber : GetRedirectBaseIndexOffset() + static_cast<int32>(sizeof(int32)); }

		/// @brief True when a zero-length entry at EntryAddr is one Stride of padding rather than a redirect,
		/// because a redirect there would miss RedirectAlignment.
		inline bool IsRedirectPadding(uintptr_t EntryAddr, int32 NameLen) const
		{
			if (NameLen != 0 || RedirectAlignment <= 1)
				return false;

			const uintptr_t Fields = EntryAddr + static_cast<uintptr_t>(std::min(GetRedirectBaseIndexOffset(), GetRedirectNumberOffset()));
			return Fields % static_cast<uintptr_t>(RedirectAlignment) != 0;
		}
	} FNameEntry;

	FNamePoolLayout()
	    : BlocksBit(0x10),
	      MaxChunkIndex(-1),
	      ByteCursor(-1),
	      Blocks(-1),
	      FNameEntry({-1, -1, -1, nullptr, nullptr, -1, -1, 0x1, nullptr, -1, -1, 0})
	{
	}

	inline bool IsValid() const override { return BlocksBit != -1 && Blocks != -1 && FNameEntry.IsValid(); }

	inline ENamesType GetType() const override { return ENamesType::Pool; }
};

/**
 * @brief Which global object container the target uses.
 */
enum class EObjectsType
{
	Array,  ///< Single contiguous FUObjectItem allocation.
	Chunked ///< Table of chunk pointers, each chunk holding FUObjectItems.
};

/**
 * @brief Offsets needed to walk the target's global object array.
 *
 * Every offset is discovered from target memory; stock engine values are never assumed.
 */
struct IObjectsLayout
{
	virtual ~IObjectsLayout() = default;

	/// @brief Which container this layout describes.
	virtual EObjectsType GetType() const = 0;
	/// @brief True when every required offset has been resolved.
	virtual bool IsValid() const = 0;

protected:
	IObjectsLayout()                                     = default;
	IObjectsLayout(const IObjectsLayout&)                = default;
	IObjectsLayout(IObjectsLayout&&) noexcept            = default;
	IObjectsLayout& operator=(const IObjectsLayout&)     = default;
	IObjectsLayout& operator=(IObjectsLayout&&) noexcept = default;
};

/**
 * @brief Layout of a contiguous object array.
 *
 * Indexing is `*(Objects) + Idx * FUObjectItem.Size`, then the object pointer is read
 * at `FUObjectItem.Object` within that slot.
 */
struct FFixedUObjectArrayLayout : public IObjectsLayout
{
	/// @brief Offset of the pointer to the item allocation.
	int32 Objects;
	/// @brief Offset of the allocation capacity. Optional.
	int32 MaxObjects;
	/// @brief Offset of the live object count.
	int32 NumObjects;

	/// @brief Offsets within a single FUObjectItem.
	struct
	{
		/// @brief Offset of the UObject pointer within the item.
		int32 Object;
		/// @brief Byte stride between consecutive items.
		int32 Size;

		/// @brief True when every required item offset has been resolved.
		inline bool IsValid() const
		{
			return Object != -1 && Size != -1;
		}
	} FUObjectItem;

	FFixedUObjectArrayLayout()
	    : Objects(-1),
	      MaxObjects(-1),
	      NumObjects(-1),
	      FUObjectItem({-1, -1})
	{
	}

	inline EObjectsType GetType() const override
	{
		return EObjectsType::Array;
	}

	inline bool IsValid() const override
	{
		return Objects != -1 && NumObjects != -1 && FUObjectItem.IsValid();
	}
};

/**
 * @brief Layout of a chunked object array.
 *
 * Indexing is `(*Objects)[Idx / ElementsPerChunk] + (Idx % ElementsPerChunk) *
 * FUObjectItem.Size`, then the object pointer is read at `FUObjectItem.Object`.
 */
struct FChunkedUObjectArrayLayout : public IObjectsLayout
{
	/// @brief Offset of the pointer to the chunk pointer table.
	int32 Objects;
	/// @brief Offset of the live object count.
	int32 NumElements;
	/// @brief Offset of the total capacity across all chunks. Optional.
	int32 MaxElements;
	/// @brief Offset of the chunk table capacity. Optional.
	int32 MaxChunks;
	/// @brief Offset of the allocated chunk count. Optional.
	int32 NumChunks;
	/// @brief Items per chunk. A count, not an offset.
	int32 ElementsPerChunk;

	/// @brief Offsets within a single FUObjectItem.
	struct
	{
		/// @brief Offset of the UObject pointer within the item.
		int32 Object;
		/// @brief Byte stride between consecutive items.
		int32 Size;

		/// @brief True when every required item offset has been resolved.
		inline bool IsValid() const
		{
			return Object != -1 && Size != -1;
		}
	} FUObjectItem;

	FChunkedUObjectArrayLayout()
	    : Objects(-1),
	      NumElements(-1),
	      MaxElements(-1),
	      MaxChunks(-1),
	      NumChunks(-1),
	      ElementsPerChunk(-1),
	      FUObjectItem({-1, -1})
	{
	}

	inline EObjectsType GetType() const override
	{
		return EObjectsType::Chunked;
	}

	inline bool IsValid() const override
	{
		return Objects != -1 && NumElements != -1 && ElementsPerChunk != -1 && FUObjectItem.IsValid();
	}
};

/**
 * @brief The layouts in use for the current target.
 *
 * Populated by the caller once detection or a profile override has produced a layout
 * that passes validation.
 */
struct FLayouts
{
	/// @brief Layout of the global name container.
	std::unique_ptr<INamesLayout> NamesLayout = nullptr;
	/// @brief Layout of the global object array.
	std::unique_ptr<IObjectsLayout> ObjectsLayout = nullptr;
};

/**
 * @brief Discovery and validation of the target's object and name structure layouts.
 *
 * In stock Unreal Engine the structures relate as follows. This is context only; the
 * target's memory is authoritative and every offset is discovered, never assumed:
 *
 *     FUObjectArray -> ObjObjects -> FFixedUObjectArray         -> FUObjectItem
 *                                 -> FChunkedFixedUObjectArray  -> chunks -> FUObjectItem
 *     TStaticIndirectArrayThreadSafeRead -> chunks -> FNameEntry*
 *     FNamePool -> FNameEntryAllocator   -> Blocks -> packed FNameEntry records
 *
 * Games reorder members, insert padding, add fields and obfuscate data, so the
 * detector reasons only from observed memory. The one universal semantic assumption
 * is that FName index 0 decodes to "None"; nothing is assumed about later names.
 *
 * Discovery and validation are separate: detection searches for a layout and scores
 * it, while the testers apply a supplied layout exactly. Neither assigns @c MD7::Globals::GLayouts.
 */
namespace LayoutDetection
{
	// ---- Shared scan configuration ----

	/// @brief Bytes read from a candidate header when enumerating offsets.
	inline constexpr int32 kHeaderReadSize = 0x100;
	/// @brief Longest plausible FName string.
	inline constexpr int32 kMaxNameLen = 0xFF;
	/// @brief Shortest plausible FName string.
	inline constexpr int32 kMinNameLen = 1;
	/// @brief Pointer width of the target.
	inline constexpr int32 kPtrSize = static_cast<int32>(sizeof(void*));

	// ---- Objects: structure bounds ----

	/// @brief Bytes read from an item array base when detecting the item stride.
	inline constexpr int32 kItemReadSize = 0x80;
	/// @brief Largest plausible FUObjectItem size.
	inline constexpr int32 kMaxItemStride = 0x40;
	/// @brief How far into an FUObjectItem to look for the object pointer.
	inline constexpr int32 kMaxObjectSlotScan = 0x20;
	/// @brief How far into a UObject to look for its InternalIndex field.
	inline constexpr int32 kMaxIndexScan = 0x80;
	/// @brief Smallest plausible live object count.
	inline constexpr int32 kMinObjectCount = 64;
	/// @brief Largest plausible live object count.
	inline constexpr int32 kMaxObjectCount = 0x800000;
	/// @brief Capacity fields exceed the live-count ceiling, so they need a wider bound.
	inline constexpr int32 kMaxObjectCapacity = 0x8000000;
	/// @brief Smallest valid ElementsPerChunk.
	inline constexpr int32 kMinElementsPerChunk = 0x400;
	/// @brief Largest valid ElementsPerChunk.
	inline constexpr int32 kMaxElementsPerChunk = 0x100000;
	/// @brief Used only when a single chunk exists and the stride cannot be derived.
	inline constexpr int32 kDefaultElementsPerChunk = 0x10000;
	/// @brief Chunk pointers read when probing a chunk table.
	inline constexpr int32 kMaxChunkScan = 0x40;
	/// @brief Readable chunk pointers required. One allocated chunk is normal, since
	///        a chunked array grows its table only as objects are created.
	inline constexpr int32 kMinChunkPtrRun = 1;
	/// @brief Number of item slots sampled when confirming a stride.
	inline constexpr int32 kItemSampleCount = 8;
	/// @brief Item indices sampled when confirming a stride.
	inline constexpr int32 kItemSampleIndices[8] = {1, 4, 8, 20, 50, 100, 250, 500};
	/// @brief Samples that must agree on InternalIndex before a stride is accepted.
	inline constexpr int32 kIndexConsistencyCount = 5;

	// ---- Objects: count discrimination ----
	// Density below a candidate count proves nothing, since every count smaller than
	// the real one is also fully populated. The discriminator is what lies past it.

	/// @brief Entries skipped past a candidate count before probing, so a growing
	///        array cannot cause a false rejection.
	inline constexpr int32 kCountSlack = 64;
	/// @brief Slots probed past a candidate count.
	inline constexpr int32 kPastProbeCount = 8;
	/// @brief Spacing between past-count probes.
	inline constexpr int32 kPastProbeStep = 64;
	/// @brief Confidence penalty applied in proportion to a populated tail.
	inline constexpr double kPastCountPenalty = 0.55;
	/// @brief Size of the window below a candidate count used for boundary density.
	inline constexpr int32 kBoundaryWindowSize = 0x400;
	/// @brief How close, as a fraction, a candidate count must sit to the highest live
	///        index we've actually seen for it to be accepted as NumElements.
	inline constexpr double kMinCloseCandidateRatio = 0.90;
	/// @brief Minimum valid samples (a count, not a ratio) to accept a candidate through
	///        the closeness fallback, so a near-miss with barely any evidence still fails.
	inline constexpr int32 kMinValidSamplesForCloseAccept = 10;

	// ---- Names: structure bounds ----

	/// @brief How far into an entry to search for the "None" literal.
	inline constexpr int32 kNoneSearchBytes = 0x20;
	/// @brief "None" encoded as a little-endian uint32.
	inline constexpr uint32 kNoneAsUInt32 = 0x656E6F4E;
	/// @brief Character length of "None".
	inline constexpr int32 kNoneStrLen = 4;
	/// @brief Packed pool entries walked when scoring a candidate.
	inline constexpr int32 kNameWalkCount = 0x40;
	/// @brief Array entries sampled when scoring a candidate.
	inline constexpr int32 kNameSampleCount = 0x40;
	/// @brief Slots examined while gathering that sample. The engine registers hardcoded
	///        EName values at fixed indices and the enum has gaps, so a name array
	///        contains null slots and more must be visited than are collected.
	inline constexpr int32 kMaxArrayWalkSlots = 0x200;
	/// @brief Consecutive null slots taken to mean the populated range has ended.
	inline constexpr int32 kMaxConsecutiveHoles = 0x20;
	/// @brief Confirmed index samples required to accept the entry index offset. Sampled
	///        slots may land on holes, so agreement is counted rather than demanded of all.
	inline constexpr int32 kMinIndexSampleHits = 3;
	/// @brief Smallest valid ElementsPerChunk for a name array.
	inline constexpr int32 kMinNamesPerChunk = 0x400;
	/// @brief Largest valid ElementsPerChunk for a name array.
	inline constexpr int32 kMaxNamesPerChunk = 0x100000;
	/// @brief Used only when a single chunk exists.
	inline constexpr int32 kDefaultNamesPerChunk = 0x4000;
	/// @brief Largest plausible name count.
	inline constexpr int32 kMaxNameElements = 0x800000;
	/// @brief Smallest plausible name count.
	inline constexpr int32 kMinNameCount = 64;
	/// @brief Largest plausible FNamePool byte cursor.
	inline constexpr int32 kMaxByteCursor = 0x80000;
	/// @brief Block pointers walked when counting how many blocks are allocated.
	inline constexpr int32 kMaxPoolBlocks = 0x2000;
	/// @brief Entry indices sampled when locating the array index field.
	inline constexpr int32 kNameIndexSampleCount = 5;
	/// @brief Entry indices sampled when locating the array index field.
	inline constexpr int32 kNameIndexSampleIdx[5] = {1, 4, 8, 20, 50};
	/// @brief Bytes searched for a legacy array's NumElements counter.
	inline constexpr int32 kArrayNumElementsScanSize = 0x1000;
	/// @brief Bytes searched for the block or chunk pointer array
	inline constexpr int32 kNamesPointerScanSize = 0x4000;
	/// @brief Entries skipped past a candidate count before probing.
	inline constexpr int32 kNameTailMargin = 64;
	/// @brief Entries probed past a candidate count.
	inline constexpr int32 kNameTailProbe = 4;

	// ---- Names: pool entry header ----

	/// @brief A uint16 header cannot be shifted further than its own width.
	inline constexpr int32 kMaxLengthShiftCount = 0x10;
	/// @brief Number of candidate pool entry strides.
	inline constexpr int32 kPoolStrideCount = 3;
	/// @brief Candidate pool entry strides.
	inline constexpr int32 kPoolStrides[3] = {1, 2, 4};
	/// @brief Conventional wide-name mask; validated before use.
	inline constexpr int32 kDefaultNameWideMask = 0x1;
	/// @brief Conventional 10-bit length-field mask (NAME_SIZE-derived); common enough across
	/// UE games to try generically, alongside the unmasked shift, before a profile override.
	inline constexpr int32 kDefaultPoolLengthMask = 0x3FF;

	// ---- Names: FNamePool BlocksBit ----

	/// @brief Smallest BlocksBit to try, giving a 16 KB block.
	inline constexpr int32 kBlocksBitMin = 0xE;
	/// @brief Largest BlocksBit to try, giving a 1 MB block.
	inline constexpr int32 kBlocksBitMax = 0x14;
	/// @brief Fallback BlocksBit when detection is inconclusive, giving a 64 KB block.
	inline constexpr int32 kBlocksBitDefault = 0x10;
	/// @brief Votes required before the object-sampling method is trusted.
	inline constexpr int32 kBlocksBitMinVotes = 2;
	/// @brief Blocks required before the contiguity method is meaningful.
	inline constexpr int32 kBlocksBitMinPairs = 3;
	/// @brief Entries walked when measuring block 0's real capacity by exhaustion.
	inline constexpr int32 kBlockExhaustionMaxIterations = 600000;
	/// @brief Consecutive decode failures required before the exhaustion measurement
	/// concludes a block has truly ended, rather than hit an isolated bad entry (a
	/// live, actively-mutating pool can be read mid-write).
	inline constexpr int32 kExhaustionConsecutiveFailureLimit = 8;
	/// @brief Bytes searched past the last populated Blocks[] pointer for
	/// MaxChunkIndex/ByteCursor.
	inline constexpr int32 kBlocksTailScanSize = 0x1000;
	/// @brief Bytes of a UObject scanned for its FName index field.
	inline constexpr int32 kFNameFieldScan = kPtrSize * 6;

	// ---- Scoring ----

	/// @brief Weight for coherent counts, pointers and relationships.
	inline constexpr double kWeightStructural = 0.30;
	/// @brief Weight for the fraction of sampled entries that validated.
	inline constexpr double kWeightSampleRatio = 0.50;
	/// @brief Weight for objects decoded through a names candidate.
	inline constexpr double kWeightCrossValidate = 0.20;
	/// @brief Per-hit bonus for a recognized engine name, capped when applied.
	inline constexpr double kBonusKnownNames = 0.05;
	/// @brief Bonus for index 0 decoding to "None".
	inline constexpr double kBonusNoneAtZero = 0.10;
	/// @brief Tie-break applied to a preferred type; never decisive on its own.
	inline constexpr double kHintTieBreakBonus = 0.03;

	// ---- Acceptance ----

	/// @brief Confidence a candidate must reach to be accepted.
	inline constexpr double kDefaultMinConfidence = 0.60;
	/// @brief Entries sampled during deep validation.
	inline constexpr int32 kDefaultMaxSamples = 200;
	/// @brief Entries sampled by the lightweight testers.
	inline constexpr int32 kTestSampleCount = 50;
	/// @brief Fraction of samples a supplied layout must satisfy to be valid.
	inline constexpr double kTestMinValidRatio = 0.80;

	// ---- Diagnostics ----

	/// @brief Bytes of a candidate struct to dump.
	inline constexpr int32 kDumpHeaderSize = 0x900;
	/// @brief Bytes of each pointed-to target to dump.
	inline constexpr int32 kDumpFollowSize = 0x80;
	/// @brief Pointers followed per dump.
	inline constexpr int32 kDumpFollowLimit = 8;
	/// @brief Rejection reasons retained per detection run.
	inline constexpr int32 kMaxRejectReasons = 24;

	/**
	 * @brief Whether a type hint orders the search or restricts it.
	 *
	 * A hint is guidance, never proof; a hinted type must still pass full validation.
	 */
	enum class EHintMode
	{
		Prefer, ///< Try the hinted type first; another type may win on stronger evidence.
		Require ///< Accept only the hinted type.
	};

	/**
	 * @brief Tuning shared by every detector and tester, objects or names alike.
	 */
	struct FOptions
	{
		/// @brief How a derived struct's type hint is applied.
		EHintMode HintMode = EHintMode::Prefer;
		/// @brief Upper bound on entries sampled during deep validation.
		int32 MaxSamples = kDefaultMaxSamples;
		/// @brief Confidence a candidate must reach to be accepted.
		double MinimumConfidence = kDefaultMinConfidence;
		/// @brief Run the deeper validation stages.
		bool bEnableDeepValidation = true;
		/// @brief Decode sampled UObject FNames through a names candidate. Skipped when
		///        ObjectArray is not yet initialized, keeping names detection standalone.
		bool bEnableCrossValidation = true;
	};

	/**
	 * @brief Hints for discovering or testing an objects layout.
	 */
	struct FObjectsOptions : public FOptions
	{
		/// @brief Preferred objects structure kind, if known.
		std::optional<EObjectsType> ObjectsTypeHint;
		/// @brief Overrides the scan window used while discovering an objects layout.
		std::optional<int32> ScanSize;
	};

	/**
	 * @brief Hints for discovering or testing a names layout.
	 */
	struct FNamesOptions : public FOptions
	{
		/// @brief Preferred names structure kind, if known.
		std::optional<ENamesType> NamesTypeHint;

		/// @brief Overrides every scan window used while discovering a names layout.
		std::optional<int32> ScanSize;

		/// @brief Hints for an FNamePool names layout.
		struct FPoolHints
		{
			/// @brief Overrides the FNameEntry length extraction.
			std::function<int32(uint16)> GetLength;
			/// @brief Overrides the FNameEntry wide-flag extraction.
			std::function<bool(uint16)> GetIsWide;
			/// @brief Overrides the FNameEntry byte size for entries that aren't inline
			/// characters. See FNamePoolLayout::FNameEntry::GetEntryByteSize.
			std::function<int32(uint16, int32, bool)> GetEntryByteSize;
			/// @brief Forces FNameEntry.Stride, skipping the brute-force {1, 2, 4} search.
			std::optional<int32> Stride;
			/// @brief Forces the Blocks offset, skipping the pointer-run scan.
			std::optional<int32> Blocks;
			/// @brief Forces BlocksBit, skipping GetBlocksBit's own detection.
			std::optional<int32> BlocksBit;
			/// @brief Sets FNameEntry.RedirectAlignment, for allocators that pad before redirect entries.
			std::optional<int32> RedirectAlignment;
		} Pool;

		/// @brief Hints for a legacy indirect name array layout.
		struct FArrayHints
		{
			/// @brief Overrides the FNameEntry wide-flag extraction. Takes precedence
			/// over the default `NameIdx & 1` extraction.
			std::function<bool(int32)> GetIsWide;
		} Array;
	};

	/**
	 * @brief Result of discovering an objects layout.
	 */
	struct FObjectsDetectionResult
	{
		/// @brief True when Layout holds a validated layout.
		bool bSuccess = false;
		/// @brief Confidence in the selected layout, in the range [0, 1].
		double Confidence = 0.0;
		/// @brief The detected layout, or null on failure.
		std::unique_ptr<IObjectsLayout> Layout;
		/// @brief One line naming the selected layout, or why none was. Always set.
		///        Carries no function-name prefix; the caller supplies its own.
		std::string Summary;
		/// @brief Candidate scores, resolved offsets and rejection reasons. Intended for Debug.
		std::vector<std::string> Details;
	};

	/**
	 * @brief Result of discovering a names layout.
	 */
	struct FNamesDetectionResult
	{
		/// @brief True when Layout holds a validated layout.
		bool bSuccess = false;
		/// @brief Confidence in the selected layout, in the range [0, 1].
		double Confidence = 0.0;
		/// @brief The detected layout, or null on failure.
		std::unique_ptr<INamesLayout> Layout;
		/// @brief One line naming the selected layout, or why none was. Always set.
		///        Carries no function-name prefix; the caller supplies its own.
		std::string Summary;
		/// @brief Candidate scores, resolved offsets and rejection reasons. Intended for Debug.
		std::vector<std::string> Details;
	};

	/**
	 * @brief Result of validating a supplied objects layout.
	 */
	struct FObjectsTestResult
	{
		/// @brief True when the supplied layout satisfied every check.
		bool bValid = false;
		/// @brief Fraction of samples that validated, in the range [0, 1].
		double Confidence = 0.0;
		/// @brief Number of item slots examined.
		int32 SamplesTested = 0;
		/// @brief Number of item slots that held a self-consistent object.
		int32 SamplesValid = 0;
		/// @brief One line stating the sample outcome, or the first check that failed. Always
		///        set. Carries no function-name prefix; the caller supplies its own.
		std::string Summary;
		/// @brief The offsets applied, plus any further failed checks. Intended for Debug.
		std::vector<std::string> Details;
	};

	/**
	 * @brief Result of validating a supplied names layout.
	 */
	struct FNamesTestResult
	{
		/// @brief True when the supplied layout satisfied every check.
		bool bValid = false;
		/// @brief Fraction of samples that validated, in the range [0, 1].
		double Confidence = 0.0;
		/// @brief Number of name entries examined.
		int32 SamplesTested = 0;
		/// @brief Number of entries that decoded coherently.
		int32 SamplesValid = 0;
		/// @brief One line stating the decode outcome, or the first check that failed. Always
		///        set. Carries no function-name prefix; the caller supplies its own.
		std::string Summary;
		/// @brief The offsets applied, plus any further failed checks. Intended for Debug.
		std::vector<std::string> Details;
	};

	/**
	 * @brief Discovers the objects array layout at a candidate address.
	 *
	 * The candidate may be an outer FUObjectArray or ObjObjects itself; both are
	 * covered, since the embedded array is found by offset within the header scan.
	 * Returned offsets are relative to @p CandidateAddress.
	 *
	 * @param CandidateAddress Address to interpret. Must already be decrypted.
	 * @param Options Hints and tuning.
	 * @return The detected layout with its confidence and diagnostics. Never assigns @c MD7::Globals::GLayouts.
	 */
	FObjectsDetectionResult DetectObjectsLayout(uintptr_t CandidateAddress, const FObjectsOptions& Options = {});

	/**
	 * @brief Discovers the names layout at a candidate address.
	 *
	 * Both the legacy indirect array and FNamePool are tried and scored. Returned
	 * offsets are relative to @p CandidateAddress.
	 *
	 * @param CandidateAddress Address to interpret. Must already be decrypted.
	 * @param Options Hints and tuning.
	 * @return The detected layout with its confidence and diagnostics. Never assigns @c MD7::Globals::GLayouts.
	 */
	FNamesDetectionResult DetectNamesLayout(uintptr_t CandidateAddress, const FNamesOptions& Options = {});

	/**
	 * @brief Locates FNameEntryAllocator::Blocks inside an FNamePool by the allocator's own bookkeeping.
	 *
	 * CurrentBlock and CurrentByteCursor sit right before Blocks; blocks up to CurrentBlock are
	 * allocated and the next slot is null. That shape alone repeats in pool data, so every match
	 * must also pass @p IsFirstBlock, which decodes the candidate's first block.
	 *
	 * @param NamesPtr Address of the pool.
	 * @param ScanLimit How far into the pool Blocks may start.
	 * @param BlockBytes Size of one block; bounds CurrentByteCursor.
	 * @param IsFirstBlock Confirms a candidate given the address of its block 0.
	 * @param OutError Receives the reason on failure.
	 * @return Offset of Blocks from @p NamesPtr, or -1 when no candidate or more than one is confirmed.
	 */
	int32 FindPoolBlocksOffset(uintptr_t NamesPtr, size_t ScanLimit, uint32 BlockBytes, const std::function<bool(uintptr_t)>& IsFirstBlock, std::string* OutError = nullptr);

	/**
	 * @brief Validates an already-known objects layout against target memory.
	 *
	 * Applies the supplied offsets exactly, performing no discovery and leaving
	 * @p Layout unmodified.
	 *
	 * @param CandidateAddress Address the layout's offsets are relative to.
	 * @param Layout Layout to validate.
	 * @param Options Tuning; hints are ignored.
	 * @return Validity, confidence and diagnostics.
	 */
	FObjectsTestResult TestObjectsLayout(uintptr_t CandidateAddress, const IObjectsLayout* Layout, const FObjectsOptions& Options = {});

	/**
	 * @brief Validates an already-known names layout against target memory.
	 *
	 * Applies the supplied offsets exactly, performing no discovery and leaving
	 * @p Layout unmodified.
	 *
	 * @param CandidateAddress Address the layout's offsets are relative to.
	 * @param Layout Layout to validate.
	 * @param Options Tuning; hints are ignored.
	 * @return Validity, confidence and diagnostics.
	 */
	FNamesTestResult TestNamesLayout(uintptr_t CandidateAddress, const INamesLayout* Layout, const FNamesOptions& Options = {});

	/**
	 * @brief Logs the raw bytes around a candidate for offline diagnosis.
	 *
	 * Emits the candidate header as pointer and int32 slots with an ASCII view,
	 * collapsing runs of zeros, then follows each readable pointer and dumps the
	 * start of its target. Safe to call on any address.
	 *
	 * Logs at Debug, so a release build emits nothing: the dump runs to hundreds of
	 * lines and is only ever read when diagnosing a failed detection offline.
	 *
	 * @param CandidateAddress Address to dump.
	 * @param Tag Short label prefixed to every emitted line, such as "GObjects".
	 */
	void DumpCandidateMemory(uintptr_t CandidateAddress, const std::string& Tag);
} // namespace LayoutDetection