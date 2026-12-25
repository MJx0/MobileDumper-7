#include "DecryptCallbacks.h"

#include "../../Memory/IMemory.h"

template <>
std::string DecryptStringIdentity<char>(uintptr_t Address, int32 Len)
{
	return MD7::Globals::GMemory->ReadUTF8(Address, Len);
}

template <>
std::u16string DecryptStringIdentity<char16_t>(uintptr_t Address, int32 Len)
{
	return MD7::Globals::GMemory->ReadUTF16(Address, Len);
}

template <>
std::u32string DecryptStringIdentity<char32_t>(uintptr_t Address, int32 Len)
{
	return MD7::Globals::GMemory->ReadUTF32(Address, Len);
}

namespace MD7::Globals
{
	FDecryptCallbacks GDecryptCallbacks{};
}
