#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

#include "../../Memory/IMemory.h"
#include "../Core/AddressIndex.h"
#include "../Core/ChunkedArray.h"

class IArchDecoder;

namespace UEAnalyzerKitty
{


	/**
	 * @brief Call sites, indexed by callee.
	 *
	 * Needed because the most precise anchors identify *member* functions. A
	 * function like FUObjectArray::AllocateUObjectIndex reaches the object array
	 * through its `this` parameter and never materialises the global's address, so
	 * the global only appears at the call site. Without the callers, the strongest
	 * anchor in the table resolves to nothing.
	 */
	class CallGraph
	{
	public:
		/// One pass over the executable segments recording every direct call/tail-call.
		/// Kept for standalone callers; UEAnalyzer instead has the harvester record
		/// edges during its own sweep, so the image is decoded once rather than twice.
		void Build(IMemory* Memory, const IArchDecoder& Arch);

		/// @brief Records one call edge. Queries see it only after Finalize().
		void AddEdge(uint64_t Callee, uint64_t Site)
		{
			bool bInserted       = false;
			const uint32_t Index = PendingIndex_.FindOrInsert(Callee, static_cast<uint32_t>(PendingCallees_.size()), bInserted);
			if (bInserted)
				PendingCallees_.push_back(Callee);

			PendingEdgeCallee_.push_back(Index);
			PendingEdgeSite_.push_back(Site);
			++Edges_;
		}

		/// @brief Makes every edge added so far queryable; each callee keeps its sites in the order they were added.
		void Finalize();

		/// @brief Drops every recorded edge.
		void Clear();

		/// Addresses of instructions that call Callee, empty when none.
		std::span<const uint64_t> CallersOf(uint64_t Callee) const;

		/// True when some instruction calls this exact address, i.e. it is a real
		/// function entry. More reliable than any prologue heuristic.
		bool IsEntry(uint64_t Address) const { return std::binary_search(Callees_.begin(), Callees_.end(), Address); }

		/**
		 * @brief Nearest known entry at or below Address, within Window bytes.
		 *
		 * Prologue scanning can land a few instructions off the true entry, which is
		 * enough to lose every caller. Snapping to an address something actually
		 * calls fixes that.
		 */
		bool SnapToEntry(uint64_t Address, uint64_t Window, uint64_t& OutEntry) const;

		size_t EdgeCount() const { return Edges_; }

		/**
		 * @brief Value of an argument register at a call, if it is a known address.
		 *
		 * Replays the caller from its own entry to the call site with the same
		 * register propagation used everywhere else, then reads the argument register.
		 * This is how `this` is recovered: the caller does ADRP+ADD into X0 and calls.
		 *
		 * @param Memory       Backend to read code from.
		 * @param Module      Module being analysed, for bounds.
		 * @param Arch        Decoder for the module's architecture.
		 * @param CallerStart Entry of the function containing CallSite.
		 * @param CallSite    Address of the call instruction.
		 * @param ArgReg      Argument register index (0 = X0/R0, the `this` slot).
		 * @param OutValue    Receives the resolved address on success.
		 * @param OutAliasOfParam On failure, set to the index of this function's own
		 *        incoming argument register that ArgReg is an untouched copy of, or
		 *        -1 if it is not provably a copy of any of them. Lets a caller tell
		 *        "this wrapper just forwards its own `this`" from "this register's
		 *        value is genuinely unknown", without changing the success case.
		 * @return false when the register does not hold a resolvable address.
		 */
		static bool ResolveArgumentAtCall(const IMemory* Memory, const ModuleInfo& Module, const IArchDecoder& Arch, uint64_t CallerStart, uint64_t CallSite, int ArgReg, uint64_t& OutValue, int* OutAliasOfParam = nullptr);

	private:
		/// Compressed rows: the callers of Callees_[i] are Sites_[Starts_[i] .. Starts_[i + 1]).
		std::vector<uint64_t> Callees_; ///< Ascending.
		std::vector<size_t> Starts_;
		std::vector<uint64_t> Sites_;

		/// Edges added since the last Finalize(), as an index into PendingCallees_ plus the call site.
		AddressIndex PendingIndex_;
		std::vector<uint64_t> PendingCallees_;
		ChunkedArray<uint32_t> PendingEdgeCallee_;
		ChunkedArray<uint64_t> PendingEdgeSite_;

		size_t Edges_ = 0;
	};

} // namespace UEAnalyzerKitty
