#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "../../Memory/IMemory.h"
#include "../Core/UEConstants.h"


class IArchDecoder;

namespace UEAnalyzerKitty
{
	class CallGraph;


	/**
	 * @brief How a global's address was formed at a given site.
	 */
	enum class EAccessKind : uint8_t
	{
		/// The address itself was materialized into a register - "address taken".
		/// On AArch64 that is ADRP+ADD or a bare ADR.
		AddressTaken = 1 << 0,

		/// LDR through a computed base - the global is being read.
		Load = 1 << 1,

		/// STR through a computed base - the global is being written.
		Store = 1 << 2,

		/**
		 * The address was read out of a relocated pointer slot rather than computed.
		 *
		 * This is a distinct way of *naming* a global, not of using one, and it has
		 * to be recorded or the object is invisible as a container. Several UE builds
		 * reach GUObjectArray this way:
		 *
		 *      ADRP X8, #page_of_slot
		 *      LDR  X8, [X8, #slot]      ; X8 = *slot = GUObjectArray  <- IndirectBase
		 *      LDR  X9, [X8, #0x10]      ; ObjObjects
		 *
		 * Recording only the slot would leave the container itself absent from the
		 * access map, so anchored resolution could not derive the member from it.
		 */
		IndirectBase = 1 << 3,
	};

	/**
	 * @brief Read-only slice of a pool owned by an AccessMap.
	 */
	template <typename T>
	class PooledSpan
	{
	public:
		PooledSpan() = default;
		PooledSpan(const T* Data, size_t Size)
		    : Data_(Data),
		      Size_(Size)
		{
		}

		size_t size() const { return Size_; }
		bool empty() const { return Size_ == 0; }
		const T* begin() const { return Data_; }
		const T* end() const { return Data_ + Size_; }

		operator std::span<const T>() const { return {Data_, Size_}; }

	private:
		const T* Data_ = nullptr;
		size_t Size_   = 0;
	};

	/**
	 * @brief Ascending PooledSpan with set-style membership.
	 */
	template <typename T>
	class SortedSpan : public PooledSpan<T>
	{
	public:
		using PooledSpan<T>::PooledSpan;

		/// @brief 1 when Value is present, 0 otherwise. Named to match std::set.
		size_t count(T Value) const { return std::binary_search(this->begin(), this->end(), Value) ? 1u : 0u; }
	};

	/**
	 * @brief Which chunk-size constants were seen near a global.
	 *
	 * Only kNumElementsPerChunk_4_20 and kNumElementsPerChunk_4_21 are ever
	 * recorded (the harvester filters on them), so two bits hold the whole set.
	 */
	class ChunkConstantSet
	{
	public:
		void insert(uint32_t Value) { Bits_ |= BitOf(Value); }

		/// @brief 1 when Value is present, 0 otherwise. Named to match std::set.
		size_t count(uint32_t Value) const { return (Bits_ & BitOf(Value)) ? 1u : 0u; }

		bool empty() const { return Bits_ == 0; }

	private:
		static uint8_t BitOf(uint32_t Value)
		{
			if (Value == kNumElementsPerChunk_4_20)
				return 1u;
			if (Value == kNumElementsPerChunk_4_21)
				return 2u;
			return 0u;
		}

		/// No initializer, so harvest records holding one stay trivially constructible.
		uint8_t Bits_;
	};

	/**
	 * @brief Everything observed about one candidate global address.
	 */
	struct AccessInfo
	{
		uint32_t Count = 0; ///< Total observations, including those beyond the site cap.
		uint8_t Kinds  = 0; ///< Bitmask of EAccessKind.

		/// Immediates seen shortly before/after a site (MOV/MOVZ/MOVK/CMP). Used to
		/// spot NumElementsPerChunk without hardcoding an offset or a byte pattern.
		ChunkConstantSet NearbyConstants{};

		/// Access widths in bytes, split narrow (<= 4) vs pointer-width (8). Element
		/// and chunk counts are 32-bit while the tables themselves are 64-bit, so the
		/// mix says something about the shape of what lives here.
		uint32_t NarrowAccesses = 0;
		uint32_t WideAccesses   = 0;

		/// Instruction addresses that form or use this global, in scan order. Capped:
		/// a hot global can have tens of thousands of sites and we only need enough to
		/// correlate.
		PooledSpan<uint64_t> Sites;

		/// Displacements this address was reached by, relative to whatever base the
		/// compiler used. A struct member is reached at several distinct offsets from
		/// several bases; a scalar pointer is reached at one. Capped, since a hot
		/// global would otherwise accumulate thousands of entries.
		SortedSpan<int64_t> Offsets;

		/// True when this global was ever reached in the given way.
		bool HasKind(EAccessKind K) const { return (Kinds & static_cast<uint8_t>(K)) != 0; }

		/// How many different EAccessKind forms were observed.
		int DistinctKinds() const
		{
			int N = 0;
			for (uint8_t B = 1; B; B <<= 1)
				if (Kinds & B)
					++N;
			return N;
		}
	};

	/**
	 * @brief Every candidate global in an image, ascending by address.
	 *
	 * Flat arrays rather than a node-based map: an image yields hundreds of
	 * thousands of globals, and per-node allocations both cost several times the
	 * data and stayed resident in the allocator after being freed.
	 */
	class AccessMap
	{
	public:
		using Entry = std::pair<uint64_t, AccessInfo>;

		AccessMap() = default;
		AccessMap(AccessMap&&) noexcept = default;
		AccessMap& operator=(AccessMap&&) noexcept = default;

		/// Entries point into the pools, so a copy would alias the source's storage.
		AccessMap(const AccessMap&) = delete;
		AccessMap& operator=(const AccessMap&) = delete;

		/// @brief The global at exactly Address, or nullptr.
		const AccessInfo* Find(uint64_t Address) const
		{
			const auto It = std::lower_bound(Entries_.begin(), Entries_.end(), Address, [](const Entry& E, uint64_t A)
			{ return E.first < A; });
			return (It != Entries_.end() && It->first == Address) ? &It->second : nullptr;
		}

		size_t size() const { return Entries_.size(); }
		bool empty() const { return Entries_.empty(); }
		std::vector<Entry>::const_iterator begin() const { return Entries_.begin(); }
		std::vector<Entry>::const_iterator end() const { return Entries_.end(); }

	private:
		friend class AccessMapBuilder;

		std::vector<Entry> Entries_;
		std::vector<uint64_t> SitePool_;
		std::vector<int64_t> OffsetPool_;
	};

	class AccessMapBuilder;

	/**
	 * @brief Tuning for one harvest pass.
	 */
	struct HarvestOptions
	{
		/// Maximum distinct offsets recorded per global.
		uint32_t MaxOffsetsPerGlobal = 64;
		/// Maximum recorded sites per global.
		uint32_t MaxSitesPerGlobal = 512;
		/// How far after a base-forming instruction its completing add or access
		/// may appear.
		uint32_t PairWindow = 16;
		/// How many instructions of constant context to keep around a site.
		uint32_t ConstantWindow = 12;
		/// Drop computed addresses that land in executable memory.
		///
		/// Off by default, and deliberately so: a typical Android .so has only two
		/// PT_LOADs, which puts .rodata - and therefore every string literal - inside
		/// the r-x segment. Filtering on executability here discards all string
		/// references, which are what the anchor correlation depends on. Candidate
		/// filtering happens later, in IsPlausibleGlobalLocation.
		bool RequireNonExecutableTarget = false;
		/// Follow `LDR Xt,[Xn,#off]` through relocated pointer slots. Without this
		/// the most common real-world access form cannot be resolved statically.
		bool FollowIndirect = true;
	};

	/**
	 * @brief Enumerates every global address that executable code computes.
	 *
	 * This replaces "find one byte pattern". Instead of searching for a known shape,
	 * it decodes all executable bytes once and records what each base-rooted address
	 * computation actually points at, tracking register values forward so that the
	 * hoisted-base idiom resolves. For example on AArch64:
	 *
	 *      ADRP X23, #page          <- base established, possibly hoisted far away
	 *      ...                      <- dozens of unrelated instructions
	 *      LDR  X20, [X23, #disp]   <- the real access
	 *
	 * The pass itself knows none of that: it works on NormalizedInsn from an
	 * IArchDecoder, so another architecture only needs a new analyzer.
	 *
	 * Register tracking is invalidated on redefinition and at control-flow joins, so
	 * a stale base cannot manufacture a bogus global.
	 */
	class GlobalAccessHarvester
	{
	public:
		GlobalAccessHarvester();

		/// Defined out of line: the unique_ptr member holds a forward-declared type,
		/// so the destructor must be emitted where IArchDecoder is complete.
		~GlobalAccessHarvester();

		GlobalAccessHarvester(GlobalAccessHarvester&&) noexcept;
		GlobalAccessHarvester& operator=(GlobalAccessHarvester&&) noexcept;

		/**
		 * @brief Scans every executable segment of the image.
		 *
		 * @param OutCalls Optional call graph to fill while scanning. The sweep
		 *        already decodes every instruction and already recognises a call, so
		 *        letting it record the edges saves a second identical pass over the
		 *        whole image - which is what CallGraph::Build was.
		 * @return false when the image's architecture has no decoder.
		 */
		bool Run(IMemory* Memory, const IArchDecoder* Arch, const HarvestOptions& Options = {}, CallGraph* OutCalls = nullptr);

		/// Every global the scan found, keyed by address.
		const AccessMap& GetAccesses() const { return Accesses_; }

		/// Total instructions decoded, for diagnostics.
		uint64_t GetDecodedCount() const { return Decoded_; }

		/// Sites that reference a given address, empty when unknown.
		const AccessInfo* Find(uint64_t Address) const;

		/**
		 * @brief Harvests one function in isolation.
		 *
		 * Same register propagation and indirect-slot resolution as the whole-image
		 * pass, but bounded to [Start, End) and starting from a clean register state,
		 * so the result is exactly "the globals this function touches". That set is
		 * small - a median of 2 for anchored functions - which is what makes picking
		 * the right one tractable.
		 *
		 * Requires a prior Run() to have selected a decoder; it does not disturb the
		 * whole-image map.
		 *
		 * @param Memory Backend to read code from.
		 * @param Start Function entry.
		 * @param End   One past the last instruction to decode.
		 * @return The globals this function alone touches.
		 */
		AccessMap ScanFunction(const IMemory* Memory, uint64_t Start, uint64_t End, const HarvestOptions& Options = {}) const;

	private:
		void ScanRange(const IMemory* Memory, uint64_t Start, uint64_t End, const HarvestOptions& Options, AccessMapBuilder& Out, CallGraph* OutCalls);

		/// Shared walker behind both the whole-image and per-function passes.
		void Walk(const IMemory* Memory, uint64_t Start, uint64_t End, const HarvestOptions& Options, AccessMapBuilder& Out, uint64_t* DecodedOut, CallGraph* OutCalls = nullptr) const;

		AccessMap Accesses_;
		/// Fetched once in Run(): GetUnrealModule() returns by value, so it must
		/// never be called from the per-instruction path.
		ModuleInfo Module_;
		uint64_t Decoded_ = 0;
		/// Borrowed, not owned: the caller chooses the decoder and must keep it
		/// alive for the harvester's lifetime.
		const IArchDecoder* Arch_ = nullptr;
	};

} // namespace UEAnalyzerKitty
