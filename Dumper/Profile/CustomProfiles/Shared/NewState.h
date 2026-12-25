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

	/*void OverrideSettings(FSettings &Settings) const override
	{
	    Settings.Debug.bGenerateAssertionFile = false;
	}*/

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

		if (GetGameVariant() == NewStateProfile::GameVariant::Default)
		{
			Settings.CppGenerator.DecryptionUtils.DecryptFNameUTF8FuncBody = fmt::format(R"({{
	if (!Data || Len <= 0)
		return;

	uint64_t Key = {};

	for (int32_t i = 0; i < Len; ++i)
	{{
		uint8_t Char = static_cast<uint8_t>(Data[i]);

		Char = static_cast<uint8_t>(
		    (((Char >> 1) & 7) |
		     ((Char & 1) << 3) |
		     (((Char >> 1) & 8) << 4) |
		     ((Char >> 5) << 4)) -
		    static_cast<uint8_t>(Key));

		Data[i] = static_cast<char>(Char);

		uint32_t Key32 = static_cast<uint32_t>(Key);

		Key += ((((Key32 >> 13) | (static_cast<uint8_t>(Key >> 8))) & 3) |
		        (((Key32 >> 22) & 0x1C) << 3) |
		        (((Key32 >> 27) & 0x1F) << 3)) ^
		       0x91;

		Key = (Key >> 56) | (Key << 8);
	}}
}})",
			                                                                             kFNameKey);

			Settings.CppGenerator.DecryptionUtils.DecryptFNameUTF16FuncBody = fmt::format(R"({{
	if (!Data || Len <= 0)
		return;

	uint64_t Key = {};

	for (int32_t i = 0; i < Len; ++i)
	{{
		uint16_t Char   = static_cast<uint16_t>(Data[i]);
		uint8_t LowByte = static_cast<uint8_t>(Char);

		LowByte = static_cast<uint8_t>(
		    (((LowByte >> 1) & 7) |
		     ((LowByte & 1) << 3) |
		     (((LowByte >> 1) & 8) << 4) |
		     ((LowByte >> 5) << 4)) -
		    static_cast<uint8_t>(Key));

		Data[i] = static_cast<char16_t>((Char & 0xFF00) | LowByte);

		uint32_t Key32 = static_cast<uint32_t>(Key);

		Key += ((((Key32 >> 13) | (static_cast<uint8_t>(Key >> 8))) & 3) |
		        (((Key32 >> 22) & 0x1C) << 3) |
		        (((Key32 >> 27) & 0x1F) << 3)) ^
		       0x91;

		Key = (Key >> 56) | (Key << 8);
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
	static constexpr uint64 kFNameKey          = 354233679;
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

	void DecryptFNameUTF8(char* Data, int32_t Len) const
	{
		if (!Data || Len <= 0)
			return;

		if (GetGameVariant() == NewStateProfile::GameVariant::Default)
		{
			uint64_t Key = kFNameKey;

			for (int32_t i = 0; i < Len; ++i)
			{
				uint8_t Char = static_cast<uint8_t>(Data[i]);

				Char = static_cast<uint8_t>(
				    (((Char >> 1) & 7) |
				     ((Char & 1) << 3) |
				     (((Char >> 1) & 8) << 4) |
				     ((Char >> 5) << 4)) -
				    static_cast<uint8_t>(Key));

				Data[i] = static_cast<char>(Char);

				uint32_t Key32 = static_cast<uint32_t>(Key);

				Key += ((((Key32 >> 13) | (static_cast<uint8_t>(Key >> 8))) & 3) |
				        (((Key32 >> 22) & 0x1C) << 3) |
				        (((Key32 >> 27) & 0x1F) << 3)) ^
				       0x91;

				Key = Utils::Memory::Ror(uint64_t(Key), 56);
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
				uint16_t Char   = static_cast<uint16_t>(Data[i]);
				uint8_t LowByte = static_cast<uint8_t>(Char);

				LowByte = static_cast<uint8_t>(
				    (((LowByte >> 1) & 7) |
				     ((LowByte & 1) << 3) |
				     (((LowByte >> 1) & 8) << 4) |
				     ((LowByte >> 5) << 4)) -
				    static_cast<uint8_t>(Key));

				Data[i] = static_cast<char16_t>((Char & 0xFF00) | LowByte);

				uint32_t Key32 = static_cast<uint32_t>(Key);

				Key += ((((Key32 >> 13) | (static_cast<uint8_t>(Key >> 8))) & 3) |
				        (((Key32 >> 22) & 0x1C) << 3) |
				        (((Key32 >> 27) & 0x1F) << 3)) ^
				       0x91;

				Key = Utils::Memory::Ror(uint64_t(Key), 56);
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