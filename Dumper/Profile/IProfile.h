#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "../Engine/OffsetFinder/DecryptCallbacks.h"
#include "../Engine/OffsetFinder/Offsets.h"
#include "../Engine/Unreal/ObjectArray.h"
#include "../Memory/IMemory.h"
#include "../Architecture/IArchDecoder.h"
#include "../Settings.h"
#include "../Utils/Logger.h"
#include "../Utils/Utils.h"

/**
 * @brief Base interface for game-specific profiles.
 */
class IProfile
{
public:
	IProfile()          = default;
	virtual ~IProfile() = default;

protected:
	IProfile(const IProfile&)                = default;
	IProfile(IProfile&&) noexcept            = default;
	IProfile& operator=(const IProfile&)     = default;
	IProfile& operator=(IProfile&&) noexcept = default;

public:
	/**
	 * @brief Returns the game identifier.
	 */
	virtual std::string GetGameIdentifier() const;

	/**
	 * @brief Returns the game version.
	 */
	virtual std::string GetGameVersion() const;

	/**
	 * @brief Returns the games supported by this profile.
	 */
	inline virtual std::vector<std::string> GetSupportedGames() const
	{
		return {GetGameIdentifier()};
	}

	/// @brief Address of GUObjectArray or ObjObjects.
	inline virtual uintptr_t GetGObjects() const
	{
		uintptr_t Sym = MD7::Globals::GMemory->FindUnrealSymbol("GUObjectArray");
		if (Sym != 0)
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "GetGObjects: GObjects Resolved via exported symbol \"GUObjectArray\"\n");
		return Sym;
	}


	/// @brief Resolves the layout of the global objects structure.
	/// @param ObjectsPtr Address of the global objects structure.
	/// @param Out Receives the resolved objects layout on success; set to @c nullptr on failure.
	/// @param OutError Optional. Receives why resolution failed, possibly several lines separated by '\n'. Left untouched on success.
	/// @return @c true if a fixed or chunked objects layout was successfully resolved; otherwise @c false.
	inline virtual bool ResolveGObjectsLayout(uintptr_t ObjectsPtr, std::unique_ptr<IObjectsLayout>& Out, std::string* OutError = nullptr) const
	{
		Out.reset();

		LayoutDetection::FObjectsDetectionResult Result = LayoutDetection::DetectObjectsLayout(ObjectsPtr);

		if (!Result.bSuccess)
		{
			if (OutError)
			{
				*OutError = Result.Summary;
				for (const std::string& Line : Result.Details)
					OutError->append("\n").append(Line);
			}

			return false;
		}

		for (const std::string& Line : Result.Details)
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "ResolveGObjectsLayout: {}\n", Line);

		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "ResolveGObjectsLayout: Detected {}\n", Result.Summary);
		Out = std::move(Result.Layout);
		return true;
	}

	/// @brief Address of MD7::Globals::GNames or NamePoolData.
	inline virtual uintptr_t GetGNames() const
	{
		uintptr_t GNameBlocksDebug = MD7::Globals::GMemory->FindUnrealSymbol("GNameBlocksDebug");
		if (GNameBlocksDebug != 0)
		{
			uintptr_t NamePoolBlocks = MD7::Globals::GMemory->Read<uintptr_t>(GNameBlocksDebug);
			if (NamePoolBlocks != 0)
			{
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "GetGNames: GNames Resolved via exported symbol \"GNameBlocksDebug\"\n");

				// Safe to hardcode offset here.
#ifdef __APPLE__
				return NamePoolBlocks - 0xD0;
#else
#ifdef __LP64__
				return NamePoolBlocks - 0x40;
#else
				return NamePoolBlocks - 0x30;
#endif
#endif
			}
		}

		uintptr_t GFNameTable = MD7::Globals::GMemory->FindUnrealSymbol("GFNameTableForDebuggerVisualizers_MT");
		if (GFNameTable != 0)
		{
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "GetGNames: GNames Resolved via exported symbol \"GFNameTableForDebuggerVisualizers_MT\"\n");
			return GFNameTable;
		}

		uintptr_t GNamesGetIsInitialized = MD7::Globals::GMemory->FindUnrealSymbol("_ZN5FName16GetIsInitializedEv");
		if (GNamesGetIsInitialized != 0)
		{
			std::vector<uint32_t> Insns(8, 0);
			MD7::Globals::GMemory->ReadBytes(GNamesGetIsInitialized, Insns.data(), Insns.size() * sizeof(uint32_t));
#if defined(__LP64__)
			// ADRL X0, addr  →  ADRP X0, page ; ADD X0, X0, #off
			uintptr_t Address = Utils::Arm64::Find_ADRP_Final_Address(Insns, GNamesGetIsInitialized);
#else
			// LDR R0, [PC, #off] ; ADD R0, PC, R0
			uintptr_t Address = Utils::Arm32::Find_LDR_ADD_PC_Address(Insns, GNamesGetIsInitialized, MD7::Globals::GMemory.get());
#endif
			if (Address != 0)
			{
				Address = Utils::Memory::AlignUp(Address + 1, static_cast<uintptr_t>(sizeof(uintptr_t)));
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "GetGNames: GNames Resolved via exported symbol \"_ZN5FName16GetIsInitializedEv\"\n");
				return Address;
			}
		}

		return 0;
	}


	/// @brief Resolves the layout of the global names structure.
	/// @param NamesPtr Address of the global names structure.
	/// @param Out Receives the resolved names layout on success; set to @c nullptr on failure.
	/// @param OutError Optional. Receives why resolution failed, possibly several lines separated by '\n'. Left untouched on success.
	/// @return @c true if a names pool or names array layout was successfully resolved; otherwise @c false.
	inline virtual bool ResolveGNamesLayout(uintptr_t NamesPtr, std::unique_ptr<INamesLayout>& Out, std::string* OutError = nullptr) const
	{
		Out.reset();

		LayoutDetection::FNamesDetectionResult Result = LayoutDetection::DetectNamesLayout(NamesPtr);

		if (!Result.bSuccess)
		{
			if (OutError)
			{
				*OutError = Result.Summary;
				for (const std::string& Line : Result.Details)
					OutError->append("\n").append(Line);
			}

			return false;
		}

		for (const std::string& Line : Result.Details)
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "ResolveGNamesLayout: {}\n", Line);

		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "ResolveGNamesLayout: Detected {}\n", Result.Summary);
		Out = std::move(Result.Layout);
		return true;
	}

	/**
	 * @brief Applies profile-specific settings overrides.
	 * @param[in,out] Settings Settings to override.
	 */
	inline virtual void OverrideSettings(FSettings& Settings) const
	{
		((void)Settings);
	}

	/**
	 * @brief Applies profile-specific generator offset overrides.
	 * @param[in,out] Offsets Offsets to override.
	 */
	inline virtual void OverrideInGenOffsets(FInGenOffsets& Offsets) const { ((void)Offsets); }

	/**
	 * @brief Applies profile-specific SDK offset overrides.
	 * @param[in,out] Offsets Offsets to override.
	 */
	inline virtual void OverrideInSKOffsets(FInSDKOffsets& Offsets) const { ((void)Offsets); }

	/**
	 * @brief Applies profile-specific value decryption overrides.
	 * @param[in,out] Callbacks Decrypt callbacks to override.
	 */
	inline virtual void OverrideDecryptCallbacks(FDecryptCallbacks& Callbacks) const { ((void)Callbacks); }

	/**
	 * @brief Retrieves an FObjectItem by index.
	 * @param[in] ObjectsPtr MD7::Globals::GObjects address.
	 * @param[in] Layout MD7::Globals::GObjects layout.
	 * @param[in] Index Object index.
	 * @return FObjectItem pointer, or nullptr.
	 */
	virtual uintptr_t GetObjectByIndex(uintptr_t ObjectsPtr, const std::unique_ptr<IObjectsLayout>& Layout, int32 Index) const
	{
		if (ObjectsPtr == 0 || !Layout || Index < 0 || Index > ObjectArray::Num())
			return 0;

		const uintptr_t ItemAddr = GetObjectItemAddress(ObjectsPtr, *Layout, Index);

		if (Layout->GetType() == EObjectsType::Array)
		{
			const uintptr_t ObjectAddr = ItemAddr + static_cast<const FFixedUObjectArrayLayout*>(Layout.get())->FUObjectItem.Object;
			return MD7::Globals::GDecryptCallbacks.FixedObjects.FUObjectItem.Object({.Address = ObjectAddr, .RawValue = MD7::Globals::GMemory->Read<uintptr_t>(ObjectAddr)});
		}

		const uintptr_t ObjectAddr = ItemAddr + static_cast<const FChunkedUObjectArrayLayout*>(Layout.get())->FUObjectItem.Object;
		return MD7::Globals::GDecryptCallbacks.ChunkedObjects.FUObjectItem.Object({.Address = ObjectAddr, .RawValue = MD7::Globals::GMemory->Read<uintptr_t>(ObjectAddr)});
	}

	/**
	 * @brief Address of the FUObjectItem at @p Index, with the array and chunk pointers decrypted.
	 * @param[in] ObjectsPtr MD7::Globals::GObjects address.
	 * @param[in] Layout MD7::Globals::GObjects layout.
	 * @param[in] Index Object index; not range-checked.
	 * @return Item address.
	 */
	static uintptr_t GetObjectItemAddress(uintptr_t ObjectsPtr, const IObjectsLayout& Layout, int32 Index)
	{
		if (Layout.GetType() == EObjectsType::Array)
		{
			const FFixedUObjectArrayLayout& L = static_cast<const FFixedUObjectArrayLayout&>(Layout);
			const uintptr_t ObjectsAddr       = ObjectsPtr + L.Objects;
			const uintptr_t BaseAddr          = MD7::Globals::GDecryptCallbacks.FixedObjects.Objects({.Address = ObjectsAddr, .RawValue = MD7::Globals::GMemory->Read<uintptr_t>(ObjectsAddr)});
			return BaseAddr + static_cast<uintptr_t>(Index) * L.FUObjectItem.Size;
		}

		const FChunkedUObjectArrayLayout& L = static_cast<const FChunkedUObjectArrayLayout&>(Layout);
		const int32 ChunkIndex              = Index / L.ElementsPerChunk;
		const int32 InChunkIdx              = Index % L.ElementsPerChunk;
		const uintptr_t ObjectsAddr         = ObjectsPtr + L.Objects;
		const uintptr_t ChunksBase          = MD7::Globals::GDecryptCallbacks.ChunkedObjects.Objects({.Address = ObjectsAddr, .RawValue = MD7::Globals::GMemory->Read<uintptr_t>(ObjectsAddr)});
		const uintptr_t ChunkSlot           = ChunksBase + ChunkIndex * sizeof(void*);
		const uintptr_t ChunkAddr           = MD7::Globals::GDecryptCallbacks.ChunkedObjects.Chunk({.Address = ChunkSlot, .Index = ChunkIndex, .RawValue = MD7::Globals::GMemory->Read<uintptr_t>(ChunkSlot)});
		return ChunkAddr + static_cast<uintptr_t>(InChunkIdx) * L.FUObjectItem.Size;
	}

	/**
	 * @brief Retrieves a FNameEntry by index.
	 * @param[in] NamesPtr MD7::Globals::GNames pointer.
	 * @param[in] NamesLayout MD7::Globals::GNames layout.
	 * @param[in] Idx Name index.
	 * @return FNameEntry pointer, or nullptr.
	 */
	virtual uintptr_t GetNameEntryByIndex(uintptr_t NamesPtr, const std::unique_ptr<INamesLayout>& NamesLayout, int32_t Idx) const
	{
		if (NamesPtr == 0 || !NamesLayout || Idx < 0)
			return 0;

		if (NamesLayout->GetType() == ENamesType::Array)
		{
			const FNameArrayLayout* Layout = static_cast<const FNameArrayLayout*>(NamesLayout.get());
			if (Layout->ElementsPerChunk <= 0)
				return 0;

			const int32 ChunkIdx = Idx / Layout->ElementsPerChunk;
			const int32 InChunk  = Idx % Layout->ElementsPerChunk;

			const uintptr_t ChunkSlot = NamesPtr + Layout->Chunks + ChunkIdx * sizeof(void*);
			uintptr_t ChunkAddr       = MD7::Globals::GMemory->Read<uintptr_t>(ChunkSlot);
			ChunkAddr                 = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = ChunkSlot, .Index = ChunkIdx, .RawValue = ChunkAddr});

			const uintptr_t EntrySlot = ChunkAddr + InChunk * sizeof(void*);
			uintptr_t NameEntry       = MD7::Globals::GMemory->Read<uintptr_t>(EntrySlot);
			NameEntry                 = MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = EntrySlot, .Index = InChunk, .RawValue = NameEntry});

			if (MD7::Globals::GMemory->IsAddressReadable(NameEntry, 1))
				return NameEntry;
		}
		else
		{
			auto Layout = reinterpret_cast<FNamePoolLayout*>(NamesLayout.get());

			const int32 ChunkIdx      = Idx >> Layout->BlocksBit;
			const int32 InChunk       = Idx & ((1 << Layout->BlocksBit) - 1);
			const int32 InChunkOffset = InChunk * Layout->FNameEntry.Stride;

			if (ChunkIdx < 0)
				return 0;

			const uintptr_t ChunkSlot = NamesPtr + Layout->Blocks + ChunkIdx * sizeof(void*);
			uintptr_t ChunkAddr       = MD7::Globals::GMemory->Read<uintptr_t>(ChunkSlot);
			ChunkAddr                 = MD7::Globals::GDecryptCallbacks.NameStorage.Chunk({.Address = ChunkSlot, .Index = ChunkIdx, .RawValue = ChunkAddr});

			if (MD7::Globals::GMemory->IsAddressReadable(ChunkAddr))
			{
				const uintptr_t NameEntry = ChunkAddr + InChunkOffset;
				return MD7::Globals::GDecryptCallbacks.NameStorage.Entry({.Address = NameEntry, .Index = InChunk, .RawValue = NameEntry});
			}
		}

		return 0;
	}

	/**
	 * @brief Resolves a numbered-name redirect entry (FNamePool header length 0) to
	 * the base entry's comparison index and the raw stored Number. Pool layouts only.
	 * @param[in] NamesPtr MD7::Globals::GNames pointer.
	 * @param[in] NamesLayout MD7::Globals::GNames layout.
	 * @param[in] NameEntry The redirect entry's address.
	 * @return The base entry's comparison index and the raw stored Number.
	 */
	virtual FNumberedNameRedirect ResolveNumberedNameRedirect(uintptr_t NamesPtr, const std::unique_ptr<INamesLayout>& NamesLayout, uintptr_t NameEntry) const
	{
		((void)NamesPtr);

		if (!NamesLayout || NamesLayout->GetType() != ENamesType::Pool)
			return FNumberedNameRedirect{};

		const FNamePoolLayout* Layout = reinterpret_cast<const FNamePoolLayout*>(NamesLayout.get());

		FNumberedNameRedirect Result;
		Result.BaseIndex = MD7::Globals::GMemory->Read<int32>(NameEntry + Layout->FNameEntry.GetRedirectBaseIndexOffset());
		Result.Number    = MD7::Globals::GMemory->Read<int32>(NameEntry + Layout->FNameEntry.GetRedirectNumberOffset());
		return Result;
	}

	/**
	 * @brief Gets string of a FNameEntry.
	 * @param[in] NamesPtr MD7::Globals::GNames pointer.
	 * @param[in] NamesLayout MD7::Globals::GNames layout.
	 * @param[in] NameEntry FNameEntry pointer.
	 * @return FNameEntry string.
	 */
	virtual std::wstring GetNameEntryString(uintptr_t NamesPtr, const std::unique_ptr<INamesLayout>& NamesLayout, uintptr_t NameEntry) const
	{
		// Readability is checked for exactly the bytes read: an entry or string can end a few bytes
		// before an unmapped page, where a pointer-sized check would fail a readable name.
		if (!NamesLayout || !MD7::Globals::GMemory->IsAddressReadable(NameEntry, 1))
			return std::wstring();

		bool IsWide       = false;
		int StrLen        = 0;
		int StrNumber     = 0;
		uintptr_t StrAddr = 0;

		if (NamesLayout->GetType() == ENamesType::Array)
		{
			FNameArrayLayout* Layout = reinterpret_cast<FNameArrayLayout*>(NamesLayout.get());

			const uintptr_t IndexAddr = NameEntry + Layout->FNameEntry.Index;
			const int32 NameIdx       = static_cast<int32>(MD7::Globals::GDecryptCallbacks.NameArray.FNameEntry.Index({.Address = IndexAddr, .RawValue = MD7::Globals::GMemory->Read<uint32>(IndexAddr)}));

			IsWide  = Layout->FNameEntry.GetIsWide ? Layout->FNameEntry.GetIsWide(NameIdx) : (NameIdx & 1);
			StrLen  = MD7::Globals::GSettings.General.MaxFNameLen;
			StrAddr = NameEntry + Layout->FNameEntry.String;
		}
		else
		{
			auto Layout = reinterpret_cast<FNamePoolLayout*>(NamesLayout.get());

			auto ReadEntryHeader = [&Layout](uintptr_t Entry) -> uint16
			{
				const uintptr_t HeaderAddr = Entry + Layout->FNameEntry.Header;
				return MD7::Globals::GDecryptCallbacks.NamePool.FNameEntry.Header({.Address = HeaderAddr, .RawValue = MD7::Globals::GMemory->Read<uint16>(HeaderAddr)});
			};

			uint16 HeaderWithoutNumber = ReadEntryHeader(NameEntry);
			int32 NameLen              = Layout->FNameEntry.GetLength(HeaderWithoutNumber);

			if (NameLen == 0)
			{
				const FNumberedNameRedirect Redirect = ResolveNumberedNameRedirect(NamesPtr, NamesLayout, NameEntry);
				StrNumber                            = Redirect.Number;

				NameEntry = GetNameEntryByIndex(NamesPtr, NamesLayout, Redirect.BaseIndex);

				if (!MD7::Globals::GMemory->IsAddressReadable(NameEntry, 1))
					return std::wstring();

				HeaderWithoutNumber = ReadEntryHeader(NameEntry);
				NameLen             = Layout->FNameEntry.GetLength(HeaderWithoutNumber);
			}

			IsWide  = Layout->FNameEntry.GetIsWide(HeaderWithoutNumber);
			StrLen  = NameLen;
			StrAddr = NameEntry + Layout->FNameEntry.String;
			StrAddr = MD7::Globals::GDecryptCallbacks.NamePool.FNameEntry.StringAddr({.Address = NameEntry, .RawValue = StrAddr});
		}

		if (StrLen <= 0 || StrLen > MD7::Globals::GSettings.General.MaxFNameLen || (IsWide && DisableWideNameEntry()))
			return std::wstring();

		// A pool entry knows its length; the array layout reads up to a terminator, so only its first character is certain.
		const size_t CharSize  = !IsWide ? sizeof(char) : (InternalSettings::bUseChar16String ? sizeof(char16_t) : sizeof(char32_t));
		const size_t CharCount = NamesLayout->GetType() == ENamesType::Pool ? static_cast<size_t>(StrLen) : 1;

		if (!MD7::Globals::GMemory->IsAddressReadable(StrAddr, CharCount * CharSize))
			return std::wstring();

		std::wstring Result;

		if (IsWide)
		{
			if (!InternalSettings::bUseChar16String)
			{
				std::u32string Str = MD7::Globals::GMemory->ReadUTF32(StrAddr, StrLen, MD7::Globals::GDecryptCallbacks.String.UTF32);

				if (!Str.empty())
				{
					Result = Utils::String::UTF32ToWString(Str);
				}
			}
			else
			{
				std::u16string Str = MD7::Globals::GMemory->ReadUTF16(StrAddr, StrLen, MD7::Globals::GDecryptCallbacks.String.UTF16);

				if (!Str.empty())
				{
					Result = Utils::String::UTF16ToWString(Str);
				}
			}
		}
		else
		{
			std::string Str = MD7::Globals::GMemory->ReadUTF8(StrAddr, StrLen, MD7::Globals::GDecryptCallbacks.String.UTF8);

			if (!Str.empty())
			{
				Result = Utils::String::StringToWString(Str);
			}
		}

		if (!Result.empty() && StrNumber > 0)
			return Result + L'_' + std::to_wstring(StrNumber - 1);

		return Result;
	}

	/**
	 * @brief Wether to disable wide FNameEntry or not.
	 * Returning true will make @ref GetNameEntryString skip wide FNameEntry
	 */
	inline virtual bool DisableWideNameEntry() const
	{
		return false;
	}

	/**
	 * @brief Whether the dump must run with the target's threads suspended, even where the user did not ask for it.
	 * For a game that frees or rewrites memory the dumper reads, such as name chunks it decompresses on demand.
	 */
	inline virtual bool ForceSuspendTarget() const
	{
		return false;
	}
};

namespace MD7::Globals
{
	/**
	 * @brief Global active game profile.
	 */
	inline std::shared_ptr<IProfile> GProfile = nullptr;
}
