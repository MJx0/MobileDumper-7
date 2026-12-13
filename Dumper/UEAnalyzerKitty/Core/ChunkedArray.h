#pragma once

#include <algorithm>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <vector>

namespace UEAnalyzerKitty
{

	/**
	 * @brief Append-only array whose chunks double in size and never move.
	 *
	 * Growing never copies, so a large array costs its own size instead of the
	 * old-plus-new peak of a std::vector reallocation, and references stay valid.
	 */
	template <typename T>
	class ChunkedArray
	{
		// Chunks are left uninitialised so the untouched tail of the last one is never paged in.
		static_assert(std::is_trivially_copyable_v<T> && std::is_trivially_default_constructible_v<T>);

		static constexpr size_t kFirstChunkShift = 8;
		static constexpr size_t kFirstChunk      = size_t{1} << kFirstChunkShift;

	public:
		size_t size() const { return Size_; }
		bool empty() const { return Size_ == 0; }

		T& operator[](size_t Index)
		{
			size_t Chunk = 0, Offset = 0;
			Locate(Index, Chunk, Offset);
			return Chunks_[Chunk][Offset];
		}

		const T& operator[](size_t Index) const
		{
			size_t Chunk = 0, Offset = 0;
			Locate(Index, Chunk, Offset);
			return Chunks_[Chunk][Offset];
		}

		void push_back(const T& Value)
		{
			if (Size_ == Capacity_)
			{
				const size_t Count = kFirstChunk << Chunks_.size();
				Chunks_.emplace_back(new T[Count]);
				Capacity_ += Count;
			}
			(*this)[Size_++] = Value;
		}

		/// @brief Frees every chunk.
		void Release()
		{
			Chunks_.clear();
			Chunks_.shrink_to_fit();
			Size_     = 0;
			Capacity_ = 0;
		}

		/// @brief Calls Fn on every element, in insertion order.
		template <typename F>
		void ForEach(F&& Fn) const
		{
			size_t Left = Size_;
			for (size_t Chunk = 0; Chunk < Chunks_.size() && Left != 0; ++Chunk)
			{
				const size_t Count = std::min(Left, kFirstChunk << Chunk);
				for (size_t i = 0; i < Count; ++i)
					Fn(Chunks_[Chunk][i]);
				Left -= Count;
			}
		}

	private:
		/// Chunk K holds the indices [kFirstChunk * (2^K - 1), kFirstChunk * (2^(K+1) - 1)).
		static void Locate(size_t Index, size_t& OutChunk, size_t& OutOffset)
		{
			const unsigned long long Biased = static_cast<unsigned long long>(Index) + kFirstChunk;
			const size_t HighBit            = static_cast<size_t>(63 - __builtin_clzll(Biased));
			OutChunk                        = HighBit - kFirstChunkShift;
			OutOffset                       = static_cast<size_t>(Biased - (1ull << HighBit));
		}

		std::vector<std::unique_ptr<T[]>> Chunks_;
		size_t Size_     = 0;
		size_t Capacity_ = 0;
	};

} // namespace UEAnalyzerKitty
