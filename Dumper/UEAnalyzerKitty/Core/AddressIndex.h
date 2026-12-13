#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace UEAnalyzerKitty
{

	/**
	 * @brief Address to dense index map, open addressing with linear probing.
	 *
	 * Two flat arrays instead of a node per entry: a module yields hundreds of
	 * thousands of keys, and a node-based map paid an allocation for each.
	 */
	class AddressIndex
	{
	public:
		static constexpr uint32_t kNone = UINT32_MAX;

		/// @brief Value stored for Key, or kNone.
		uint32_t Find(uint64_t Key) const
		{
			if (Values_.empty())
				return kNone;

			for (size_t Slot = SlotOf(Key);; Slot = (Slot + 1) & (Values_.size() - 1))
			{
				if (Values_[Slot] == kNone)
					return kNone;
				if (Keys_[Slot] == Key)
					return Values_[Slot];
			}
		}

		/// @brief Value stored for Key; when absent, stores NewValue and sets bOutInserted.
		uint32_t FindOrInsert(uint64_t Key, uint32_t NewValue, bool& bOutInserted)
		{
			bOutInserted = false;

			// Load factor capped at 3/4, so a probe always reaches an empty slot.
			if ((Count_ + 1) * 4 > Values_.size() * 3)
				Grow();

			size_t Slot = SlotOf(Key);
			for (; Values_[Slot] != kNone; Slot = (Slot + 1) & (Values_.size() - 1))
			{
				if (Keys_[Slot] == Key)
					return Values_[Slot];
			}

			Keys_[Slot]   = Key;
			Values_[Slot] = NewValue;
			++Count_;
			bOutInserted = true;
			return NewValue;
		}

		size_t size() const { return Count_; }

		/// @brief Frees both arrays.
		void Release()
		{
			Keys_   = {};
			Values_ = {};
			Count_  = 0;
			Shift_  = 64;
		}

	private:
		size_t SlotOf(uint64_t Key) const
		{
			// Fibonacci hashing: addresses share their low bits, so take the product's high bits.
			return static_cast<size_t>((Key * 0x9E3779B97F4A7C15ull) >> Shift_);
		}

		void Grow()
		{
			const size_t NewSize = Values_.empty() ? size_t{1024} : Values_.size() * 2;

			std::vector<uint64_t> OldKeys   = std::move(Keys_);
			std::vector<uint32_t> OldValues = std::move(Values_);

			Keys_.assign(NewSize, 0);
			Values_.assign(NewSize, kNone);

			Shift_ = 64;
			for (size_t Size = NewSize; Size > 1; Size >>= 1)
				--Shift_;

			for (size_t i = 0; i < OldValues.size(); ++i)
			{
				if (OldValues[i] == kNone)
					continue;

				size_t Slot = SlotOf(OldKeys[i]);
				while (Values_[Slot] != kNone)
					Slot = (Slot + 1) & (NewSize - 1);

				Keys_[Slot]   = OldKeys[i];
				Values_[Slot] = OldValues[i];
			}
		}

		std::vector<uint64_t> Keys_;
		std::vector<uint32_t> Values_;
		size_t Count_   = 0;
		unsigned Shift_ = 64;
	};

} // namespace UEAnalyzerKitty
