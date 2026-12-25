#pragma once

#include "../../IProfile.h"

// Thanks @droidxrx
// https://github.com/MJx0/MobileDumper-7/issues/10

class NewStateProfile : public IProfile
{
public:
	NewStateProfile() = default;

	std::vector<std::string> GetSupportedGames() const override
	{
		return {"com.pubg.newstate", "com.pubg.newstate.samsung"};
	}

	void OverrideDecryptCallbacks(FDecryptCallbacks& Callbacks) const override
	{
		Callbacks.UObject.Index = [this](const FDecryptContext<int32>& Context)
		{
			return DecryptXignIntProperty(Context.Address);
		};

		Callbacks.UObject.Class = [this](const FDecryptContext<uintptr_t>& Context)
		{
			return DecryptXignPtrProperty(Context.Address);
		};

		Callbacks.UObject.Outer = [this](const FDecryptContext<uintptr_t>& Context)
		{
			return DecryptXignPtrProperty(Context.Address);
		};

		Callbacks.WeakObjectPtr.ObjectIndex = [this](const FDecryptContext<int32>& Context)
		{
			return IsWeakObjectPtrEncrypted() ? DecryptXignWeakPart(Context.Address, kXignWeakKey32, 6) : Context.RawValue;
		};

		Callbacks.WeakObjectPtr.ObjectSerialNumber = [this](const FDecryptContext<int32>& Context)
		{
			return IsWeakObjectPtrEncrypted() ? DecryptXignWeakPart(Context.Address + 0xC, kXignPropertyKey32, 7) : Context.RawValue;
		};

		Callbacks.String.UTF8 = [this](uintptr_t Address, int32 Len)
		{
			return MD7::Globals::GMemory->ReadUTF8(Address, Len, [this](char* Data, int32 Count) { DecryptFNameUTF8(Data, Count); });
		};

		Callbacks.String.UTF16 = [this](uintptr_t Address, int32 Len)
		{
			return MD7::Globals::GMemory->ReadUTF16(Address, Len, [this](char16_t* Data, int32 Count) { DecryptFNameUTF16(Data, Count); });
		};
	}

	void OverrideSettings(FSettings& Settings) const override
	{
		// SDK counterparts of the Xign property callbacks above: the key parts follow the field.
		const std::string XignPtrBody = fmt::format(R"({{
	const uint64* Values = reinterpret_cast<const uint64*>(&$FIELD$);

	if (!Values[0] || !Values[1] || !Values[2])
		return nullptr;

	const uint64 KeyPart = Values[2] ^ Values[1] ^ 0x{:X}ULL;
	return reinterpret_cast<decltype($FIELD$)>(Values[0] ^ ((KeyPart >> 1) | (KeyPart << 63)));
}})",
		                                            kXignPropertyKey64);

		Settings.CppGenerator.EngineFieldAccessors.UObject.Index = fmt::format(R"({{
	const uint32* Values = reinterpret_cast<const uint32*>(&Index);

	if (!Values[0] || !Values[1] || !Values[2])
		return 0;

	const uint32 KeyPart = Values[2] ^ Values[1] ^ 0x{:X}u;
	return static_cast<int32>(Values[0] ^ ((KeyPart >> 7) | (KeyPart << 25)));
}})",
		                                                                 kXignPropertyKey32);

		Settings.CppGenerator.EngineFieldAccessors.UObject.Class = XignPtrBody;
		Utils::String::ReplaceAll(Settings.CppGenerator.EngineFieldAccessors.UObject.Class, "$FIELD$", "Class");

		Settings.CppGenerator.EngineFieldAccessors.UObject.Outer = XignPtrBody;
		Utils::String::ReplaceAll(Settings.CppGenerator.EngineFieldAccessors.UObject.Outer, "$FIELD$", "Outer");

		// The weak pointer's size is unknown until offsets are found, so the SDK checks it itself.
		const std::string XignWeakBody = R"({
	if constexpr (sizeof(*this) < 0x18)
		return $FIELD$;

	const uint32* Values = reinterpret_cast<const uint32*>(this) + $WORD$;

	if (!Values[0] && !Values[1] && !Values[2])
		return 0;

	const uint32 KeyPart = Values[2] ^ Values[1] ^ $KEY$u;
	return static_cast<int32>(Values[0] ^ ((KeyPart >> $ROR$) | (KeyPart << (32 - $ROR$))));
})";

		Settings.CppGenerator.EngineFieldAccessors.WeakObjectPtr.ObjectIndex = XignWeakBody;
		Utils::String::ReplaceAll(Settings.CppGenerator.EngineFieldAccessors.WeakObjectPtr.ObjectIndex, "$FIELD$", "ObjectIndex");
		Utils::String::ReplaceAll(Settings.CppGenerator.EngineFieldAccessors.WeakObjectPtr.ObjectIndex, "$WORD$", "0");
		Utils::String::ReplaceAll(Settings.CppGenerator.EngineFieldAccessors.WeakObjectPtr.ObjectIndex, "$KEY$", fmt::format("0x{:X}", kXignWeakKey32));
		Utils::String::ReplaceAll(Settings.CppGenerator.EngineFieldAccessors.WeakObjectPtr.ObjectIndex, "$ROR$", "6");

		Settings.CppGenerator.EngineFieldAccessors.WeakObjectPtr.ObjectSerialNumber = XignWeakBody;
		Utils::String::ReplaceAll(Settings.CppGenerator.EngineFieldAccessors.WeakObjectPtr.ObjectSerialNumber, "$FIELD$", "ObjectSerialNumber");
		Utils::String::ReplaceAll(Settings.CppGenerator.EngineFieldAccessors.WeakObjectPtr.ObjectSerialNumber, "$WORD$", "3");
		Utils::String::ReplaceAll(Settings.CppGenerator.EngineFieldAccessors.WeakObjectPtr.ObjectSerialNumber, "$KEY$", fmt::format("0x{:X}", kXignPropertyKey32));
		Utils::String::ReplaceAll(Settings.CppGenerator.EngineFieldAccessors.WeakObjectPtr.ObjectSerialNumber, "$ROR$", "7");

		if (GetGameVariant() == NewStateProfile::GameVariant::Default)
		{
			Settings.CppGenerator.DecryptionUtils.DecryptFNameUTF8FuncBody = fmt::format(R"({{
	if (!Data || Len <= 0)
		return;

	uint64_t Key = 0x{:X}ULL;

	for (int32_t i = 0; i < Len; ++i)
	{{
		const uint8_t Char = static_cast<uint8_t>(Data[i]);

		Data[i] = static_cast<char>(static_cast<uint8_t>(
		    (((Char >> 3) & 1) | ((Char & 7) << 1) | ((((Char >> 3) & 0xE) | (Char >> 7)) << 4)) -
		    static_cast<uint8_t>(Key)));

		const uint32_t Mid = static_cast<uint32_t>(Key >> 8) & 0xFFFFFF;

		Key += (((Mid | (Mid << 5)) & 0xF8) | (((static_cast<uint32_t>(Key >> 29) & 7) | (static_cast<uint32_t>(Key) >> 24)) & 3)) ^ 0x6F;
		Key  = (Key >> 56) | (Key << 8);
	}}
}})",
			                                                                             kFNameKey);

			Settings.CppGenerator.DecryptionUtils.DecryptFNameUTF16FuncBody = fmt::format(R"({{
	if (!Data || Len <= 0)
		return;

	uint64_t Key = 0x{:X}ULL;

	for (int32_t i = 0; i < Len; ++i)
	{{
		const uint16_t Char   = static_cast<uint16_t>(Data[i]);
		const uint8_t LowByte = static_cast<uint8_t>(Char);

		Data[i] = static_cast<char16_t>((Char & 0xFF00) | static_cast<uint8_t>(
		    (((LowByte >> 3) & 1) | ((LowByte & 7) << 1) | ((((LowByte >> 3) & 0xE) | (LowByte >> 7)) << 4)) -
		    static_cast<uint8_t>(Key)));

		const uint32_t Mid = static_cast<uint32_t>(Key >> 8) & 0xFFFFFF;

		Key += (((Mid | (Mid << 5)) & 0xF8) | (((static_cast<uint32_t>(Key >> 29) & 7) | (static_cast<uint32_t>(Key) >> 24)) & 3)) ^ 0x6F;
		Key  = (Key >> 56) | (Key << 8);
	}}
}})",
			                                                                              kFNameKey);
		}
		else if (GetGameVariant() == NewStateProfile::GameVariant::Samsung)
		{
			Settings.CppGenerator.DecryptionUtils.DecryptFNameUTF8FuncBody =
			    fmt::format(R"({{
    if (!Data || Len <= 0)
        return;

    uint64_t Key = {};

    for (int32_t i = 0; i < Len; ++i)
    {{
        Data[i] = static_cast<char>(
            static_cast<uint8_t>(Data[i]) -
            static_cast<uint8_t>(Key & 0xFF));

        Key += 199;
        Key = (Key >> 56) | (Key << 8);
    }}
}})",
			                kFNameKeySamsung);

			Settings.CppGenerator.DecryptionUtils.DecryptFNameUTF16FuncBody =
			    fmt::format(R"({{
    if (!Data || Len <= 0)
        return;

    uint64_t Key = {};

    uint8_t* ByteBuffer = reinterpret_cast<uint8_t*>(Data);

    for (int32_t i = 0; i < Len; ++i)
    {{
        ByteBuffer[i] = static_cast<uint8_t>(
            ByteBuffer[i] - static_cast<uint8_t>(Key & 0xFF));

        Key += 199;
        Key = (Key >> 56) | (Key << 8);
    }}
}})",
			                kFNameKeySamsung);
		}
	}

private:
	// Encryption Keys
	static constexpr uint32 kXignPropertyKey32 = 0xB5C76D21;
	static constexpr uint64 kXignPropertyKey64 = 0xD2CA397CEA681802;
	static constexpr uint32 kXignWeakKey32     = 0xB9702B7D;
	static constexpr uint64 kFNameKey          = 0xFFFFFFFFEBE3D3B1;
	static constexpr uint64 kFNameKeySamsung   = 739036228;

	enum class GameVariant : uint
	{
		Default,
		Samsung
	};

	GameVariant GetGameVariant() const
	{
		if (GetGameIdentifier().ends_with(".samsung"))
			return GameVariant::Samsung;

		return GameVariant::Default;
	}

	int DecryptXignIntProperty(uintptr_t Address) const
	{
		uint32 Values[3]{};
		MD7::Globals::GMemory->ReadBytes(Address, Values, sizeof(Values));

		if (!Values[0] || !Values[1] || !Values[2])
			return 0;

		uint32 EncryptedIndex = Values[0];
		uint32 KeyPart        = Values[2] ^ Values[1] ^ kXignPropertyKey32;
		uint32 RotatedKey     = Utils::Memory::Ror(KeyPart, 7);
		uint32 DecryptedIndex = EncryptedIndex ^ RotatedKey;

		return DecryptedIndex;
	}

	uint64 DecryptXignPtrProperty(uintptr_t Address) const
	{
		uint64 Values[3]{};
		MD7::Globals::GMemory->ReadBytes(Address, Values, sizeof(Values));

		if (!Values[0] || !Values[1] || !Values[2])
			return 0;

		uint64 EncryptedPointer = Values[0];
		uint64 KeyPart          = Values[2] ^ Values[1] ^ kXignPropertyKey64;
		uint64 RotatedKey       = Utils::Memory::Ror(KeyPart, 1);
		uint64 DecryptedPointer = EncryptedPointer ^ RotatedKey;

		return DecryptedPointer;
	}

	bool IsWeakObjectPtrEncrypted() const
	{
		return MD7::Globals::GInSDKOffsets.WeakObjectProperty.SizeOf == 0x18;
	}

	int32 DecryptXignWeakPart(uintptr_t Address, uint32 Key, uint32 Shift) const
	{
		uint32 Values[3]{};
		MD7::Globals::GMemory->ReadBytes(Address, Values, sizeof(Values));

		if (!Values[0] && !Values[1] && !Values[2])
			return 0;

		return static_cast<int32>(Values[0] ^ Utils::Memory::Ror(Values[2] ^ Values[1] ^ Key, Shift));
	}

	void DecryptFNameUTF8(char* Data, int32_t Len) const
	{
		if (!Data || Len <= 0)
			return;

		if (GetGameVariant() == NewStateProfile::GameVariant::Default)
		{
			uint64_t Key = kFNameKey;

			for (int32_t i = 0; i < Len; ++i)
			{
				const uint8 Char = static_cast<uint8>(Data[i]);

				Data[i] = static_cast<char>(static_cast<uint8>(
				    (((Char >> 3) & 1) | ((Char & 7) << 1) | ((((Char >> 3) & 0xE) | (Char >> 7)) << 4)) -
				    static_cast<uint8>(Key)));

				const uint32 Mid = static_cast<uint32>(Key >> 8) & 0xFFFFFF;

				Key += (((Mid | (Mid << 5)) & 0xF8) | (((static_cast<uint32>(Key >> 29) & 7) | (static_cast<uint32>(Key) >> 24)) & 3)) ^ 0x6F;
				Key  = Utils::Memory::Ror(Key, 56);
			}
		}
		else if (GetGameVariant() == NewStateProfile::GameVariant::Samsung)
		{
			uint64_t Key = kFNameKeySamsung;
			for (int i = 0; i < Len; i++)
			{
				Data[i]  = static_cast<char>(static_cast<uint8_t>(Data[i]) - static_cast<uint8_t>(Key & 0xFF));
				Key     += 199;
				Key      = Utils::Memory::Ror(uint64_t(Key), 56);
			}
		}
	}

	void DecryptFNameUTF16(char16_t* Data, int32_t Len) const
	{
		if (!Data || Len <= 0)
			return;

		if (GetGameVariant() == NewStateProfile::GameVariant::Default)
		{
			uint64_t Key = kFNameKey;
		
			for (int32_t i = 0; i < Len; ++i)
			{
				const uint16 Char   = static_cast<uint16>(Data[i]);
				const uint8 LowByte = static_cast<uint8>(Char);

				Data[i] = static_cast<char16_t>((Char & 0xFF00) | static_cast<uint8>(
				    (((LowByte >> 3) & 1) | ((LowByte & 7) << 1) | ((((LowByte >> 3) & 0xE) | (LowByte >> 7)) << 4)) -
				    static_cast<uint8>(Key)));

				const uint32 Mid = static_cast<uint32>(Key >> 8) & 0xFFFFFF;

				Key += (((Mid | (Mid << 5)) & 0xF8) | (((static_cast<uint32>(Key >> 29) & 7) | (static_cast<uint32>(Key) >> 24)) & 3)) ^ 0x6F;
				Key  = Utils::Memory::Ror(Key, 56);
			}
		}
		else if (GetGameVariant() == NewStateProfile::GameVariant::Samsung)
		{
			uint64_t Key        = kFNameKeySamsung;
			uint8_t* ByteBuffer = reinterpret_cast<uint8_t*>(Data);
			for (int i = 0; i < Len; i++)
			{
				ByteBuffer[i]  = ByteBuffer[i] - static_cast<uint8_t>(Key & 0xFF);
				Key           += 199;
				Key            = Utils::Memory::Ror(uint64_t(Key), 56);
			}
		}
	}
};