#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "../Unreal/Enums.h"

/**
 * @brief What a decryption hook is handed: the stored bytes, and where they came from.
 *
 * A cipher is not always confined to the field it protects - one shipped scheme combines three
 * consecutive words starting at @ref Address - so a hook receives the address as well and may
 * read from it rather than using @ref RawValue at all.
 *
 * @ref RawValue is still supplied so an ordinary hook needs no read of its own, and so a value
 * already decoded from a bulk-read block during layout detection can be passed straight in.
 */
template <typename T>
struct FDecryptContext
{
	/// @brief Address the value was read from.
	uintptr_t Address = 0;
	/// @brief Value exactly as stored in the target, before decryption.
	T RawValue{};
};

/// @brief A decryption hook for a field of type @p T.
template <typename T>
using FDecryptFn = std::function<T(const FDecryptContext<T>&)>;

/// @brief Default hook, for a target that stores the field in the clear.
template <typename T>
inline T DecryptIdentity(const FDecryptContext<T>& Context)
{
	return Context.RawValue;
}

/// @brief Whether @p Fn is still the @ref DecryptIdentity default, ie. no profile replaced it.
template <typename T>
inline bool IsDecryptIdentity(const FDecryptFn<T>& Fn)
{
	using FDecryptFnPtr            = T (*)(const FDecryptContext<T>&);
	const FDecryptFnPtr* AsPlainFn = Fn.template target<FDecryptFnPtr>();
	return AsPlainFn && *AsPlainFn == &DecryptIdentity<T>;
}

/**
 * @brief What an indexed decryption hook is handed: as @ref FDecryptContext, plus the position of
 * this element within the series it belongs to, for a cipher that is keyed by it.
 */
template <typename T>
struct FDecryptIndexedContext
{
	/// @brief Address the value was read from.
	uintptr_t Address = 0;
	/// @brief Position of this element within its series.
	int32 Index = 0;
	/// @brief Value exactly as stored in the target, before decryption.
	T RawValue{};
};

/// @brief A decryption hook for one element of an indexed series.
template <typename T>
using FDecryptIndexedFn = std::function<T(const FDecryptIndexedContext<T>&)>;

/// @brief Default hook, for a target that stores the series in the clear.
template <typename T>
inline T DecryptIndexedIdentity(const FDecryptIndexedContext<T>& Context)
{
	return Context.RawValue;
}

/**
 * @brief A hook that reads a name string of @p CharT from @p Address, at most @p Len characters.
 *
 * The hook does the read itself, so a cipher may combine bytes from anywhere or rebuild the
 * characters from another source. It returns the decrypted string, already cut at the first
 * NUL; decrypt before cutting, as ciphertext may hold a zero byte before the real end.
 */
template <typename CharT>
using FDecryptStringFn = std::function<std::basic_string<CharT>(uintptr_t Address, int32 Len)>;

/// @brief Default hook, for a target that stores name characters in the clear. Defined in DecryptCallbacks.cpp.
template <typename CharT>
std::basic_string<CharT> DecryptStringIdentity(uintptr_t Address, int32 Len);

template <>
std::string DecryptStringIdentity<char>(uintptr_t Address, int32 Len);
template <>
std::u16string DecryptStringIdentity<char16_t>(uintptr_t Address, int32 Len);
template <>
std::u32string DecryptStringIdentity<char32_t>(uintptr_t Address, int32 Len);

/**
 * @brief Per-offset value decryption hooks.
 *
 * No hook is handed a container base, so one that needs @ref MD7::Globals::GObjects or @ref MD7::Globals::GNames reads the
 * global when it is called: both are rewritten per candidate during detection, so a captured copy
 * would go stale.
 */
struct FDecryptCallbacks
{
	/**
	 * @brief Hooks for the engine's global pointers.
	 *
	 * These transform a candidate pointer rather than a field read out of one, so take it from
	 * @ref FDecryptContext::RawValue. Nothing was read from a slot, so @ref FDecryptContext::Address
	 * carries the same candidate only because the struct has the member.
	 */
	struct FStaticsCallbacks
	{
		/// @brief Decrypts the GUObjectArray pointer.
		FDecryptFn<uintptr_t> GObjects = DecryptIdentity<uintptr_t>;
		/// @brief Decrypts the MD7::Globals::GNames pointer.
		FDecryptFn<uintptr_t> GNames = DecryptIdentity<uintptr_t>;

		/// @brief Decrypts a candidate GEngine slot value during FindStaticOffsets's fallback scan.
		FDecryptFn<uintptr_t> GEngine = DecryptIdentity<uintptr_t>;
		/// @brief Decrypts a candidate GWorld slot value during FindStaticOffsets's fallback scan.
		FDecryptFn<uintptr_t> GWorld = DecryptIdentity<uintptr_t>;
	} Statics;

	/// @brief Hooks for FName fields.
	struct FNameCallbacks
	{
		/// @brief Decrypts a comparison index.
		FDecryptFn<int32> CompIdx = DecryptIdentity<int32>;
		/// @brief Decrypts a name number.
		FDecryptFn<uint32> Number = DecryptIdentity<uint32>;
	} FName;

	/// @brief Hooks for UObject fields.
	struct FUObjectCallbacks
	{
		/// @brief Decrypts an object flags field.
		FDecryptFn<EObjectFlags> Flags = DecryptIdentity<EObjectFlags>;
		/// @brief Decrypts an internal object index.
		FDecryptFn<int32> Index = DecryptIdentity<int32>;
		/// @brief Decrypts a UClass pointer.
		FDecryptFn<uintptr_t> Class = DecryptIdentity<uintptr_t>;
		/// @brief Decrypts an outer UObject pointer.
		FDecryptFn<uintptr_t> Outer = DecryptIdentity<uintptr_t>;
	} UObject;

	/**
	 * @brief Hooks for FWeakObjectPtr fields.
	 *
	 * A wider encoding can spread both values over the whole struct, so @ref FDecryptContext::Address
	 * is the FWeakObjectPtr's own address for both hooks. @ref FDecryptContext::RawValue is the field
	 * at its stock offset: ObjectIndex at +0x0, ObjectSerialNumber at +0x4.
	 */
	struct FWeakObjectPtrCallbacks
	{
		/// @brief Decrypts the referenced object's index.
		FDecryptFn<int32> ObjectIndex = DecryptIdentity<int32>;
		/// @brief Decrypts the serial number checked against the object's item.
		FDecryptFn<int32> ObjectSerialNumber = DecryptIdentity<int32>;
	} WeakObjectPtr;

	/// @brief Hooks for UStruct fields.
	struct FUStructCallbacks
	{
		/// @brief Decrypts the super struct pointer.
		FDecryptFn<uintptr_t> SuperStruct = DecryptIdentity<uintptr_t>;
		/// @brief Decrypts the first child UField pointer.
		FDecryptFn<uintptr_t> Children = DecryptIdentity<uintptr_t>;
		/// @brief Decrypts the first child FField (property) pointer.
		FDecryptFn<uintptr_t> ChildProperties = DecryptIdentity<uintptr_t>;
		/// @brief Decrypts a struct's size in bytes.
		FDecryptFn<int32> Size = DecryptIdentity<int32>;
		/// @brief Decrypts a struct's minimum alignment.
		FDecryptFn<int16> MinAlignment = DecryptIdentity<int16>;
	} UStruct;

	/// @brief Hooks for UClass fields.
	struct FUClassCallbacks
	{
		/// @brief Decrypts a class's cast flags bitmask.
		FDecryptFn<EClassCastFlags> CastFlags = DecryptIdentity<EClassCastFlags>;
		/// @brief Decrypts the class default object pointer.
		FDecryptFn<uintptr_t> ClassDefaultObject = DecryptIdentity<uintptr_t>;
		/// @brief Decrypts the data pointer of the implemented interfaces array; its count is read as stored.
		FDecryptFn<uintptr_t> ImplementedInterfaces = DecryptIdentity<uintptr_t>;
	} UClass;

	/// @brief Hooks for UFunction fields.
	struct FUFunctionCallbacks
	{
		/// @brief Decrypts a function's flags bitmask.
		FDecryptFn<EFunctionFlags> FunctionFlags = DecryptIdentity<EFunctionFlags>;
		/// @brief Decrypts the parameter count. A hook may read a wider word from Address when the
		/// target stores the count in a larger encoded field.
		FDecryptFn<uint8> NumParams = DecryptIdentity<uint8>;
		/// @brief Decrypts the byte size of the parameter block.
		FDecryptFn<uint16> ParamSize = DecryptIdentity<uint16>;
		/// @brief Decrypts the native exec function pointer.
		FDecryptFn<uintptr_t> ExecFunction = DecryptIdentity<uintptr_t>;
	} UFunction;

	/// @brief Hooks for FProperty/UProperty fields.
	struct FPropertyCallbacks
	{
		/// @brief Decrypts a property's array dimension (element count).
		FDecryptFn<int32> ArrayDim = DecryptIdentity<int32>;
		/// @brief Decrypts a property's element size, in bytes.
		FDecryptFn<int32> ElementSize = DecryptIdentity<int32>;
		/// @brief Decrypts a property's flags bitmask.
		FDecryptFn<EPropertyFlags> PropertyFlags = DecryptIdentity<EPropertyFlags>;
		/// @brief Decrypts a property's container-relative byte offset.
		FDecryptFn<int32> Offset_Internal = DecryptIdentity<int32>;
	} Property;

	/// @brief Hooks for name container addresses, shared by the legacy array and the pool.
	struct FNameStorageCallbacks
	{
		/// @brief Decrypts a chunk or block address, indexed by its slot in the table.
		FDecryptIndexedFn<uintptr_t> Chunk = DecryptIndexedIdentity<uintptr_t>;
		/// @brief Decrypts an FNameEntry address, indexed by its position in the chunk.
		FDecryptIndexedFn<uintptr_t> Entry = DecryptIndexedIdentity<uintptr_t>;
	} NameStorage;

	/// @brief Hooks that read FNameEntry characters, given the address StringAddr resolved.
	struct FStringCallbacks
	{
		/// @brief Reads and decrypts a UTF-8 name.
		FDecryptStringFn<char> UTF8 = DecryptStringIdentity<char>;
		/// @brief Reads and decrypts a UTF-16 name.
		FDecryptStringFn<char16_t> UTF16 = DecryptStringIdentity<char16_t>;
		/// @brief Reads and decrypts a UTF-32 name.
		FDecryptStringFn<char32_t> UTF32 = DecryptStringIdentity<char32_t>;
	} String;

	/// @brief Hooks for a legacy indirect name array.
	struct FNameArrayCallbacks
	{
		/// @brief Decrypts the live name count.
		FDecryptFn<int32> NumElements = DecryptIdentity<int32>;

		/// @brief Hooks for fields within a single FNameEntry.
		struct FNameEntryCallbacks
		{
			/// @brief Decrypts the packed `(Index << 1) | bIsWide` field.
			FDecryptFn<uint32> Index = DecryptIdentity<uint32>;
		} FNameEntry;
	} NameArray;

	/// @brief Hooks for an FNamePool.
	struct FNamePoolCallbacks
	{
		/// @brief Decrypts the highest allocated block index.
		FDecryptFn<int32> MaxChunkIndex = DecryptIdentity<int32>;
		/// @brief Decrypts the write cursor within the current block.
		FDecryptFn<int32> ByteCursor = DecryptIdentity<int32>;

		/// @brief Hooks for fields within a single packed FNameEntry.
		struct FNameEntryCallbacks
		{
			/// @brief Decrypts the header holding length and flags.
			FDecryptFn<uint16> Header = DecryptIdentity<uint16>;

			/// @brief Resolves the address an entry's characters are read from. Takes the
			/// candidate address from RawValue; Address carries the FNameEntry address.
			FDecryptFn<uintptr_t> StringAddr = DecryptIdentity<uintptr_t>;
		} FNameEntry;
	} NamePool;

	/// @brief Hooks for a contiguous object array.
	struct FFixedObjectsCallbacks
	{
		/// @brief Decrypts the pointer to the item allocation.
		FDecryptFn<uintptr_t> Objects = DecryptIdentity<uintptr_t>;
		/// @brief Decrypts the live object count.
		FDecryptFn<int32> NumObjects = DecryptIdentity<int32>;
		/// @brief Decrypts the allocation capacity.
		FDecryptFn<int32> MaxObjects = DecryptIdentity<int32>;

		/// @brief Hooks for fields within a single FUObjectItem.
		struct FUObjectItemCallbacks
		{
			/// @brief Decrypts the UObject pointer within an item.
			FDecryptFn<uintptr_t> Object = DecryptIdentity<uintptr_t>;
		} FUObjectItem;
	} FixedObjects;

	/// @brief Hooks for a chunked object array.
	struct FChunkedObjectsCallbacks
	{
		/// @brief Decrypts the pointer to the chunk pointer table.
		FDecryptFn<uintptr_t> Objects = DecryptIdentity<uintptr_t>;
		/// @brief Decrypts a chunk address, indexed by its slot in the chunk pointer table.
		FDecryptIndexedFn<uintptr_t> Chunk = DecryptIndexedIdentity<uintptr_t>;
		/// @brief Decrypts the live object count.
		FDecryptFn<int32> NumElements = DecryptIdentity<int32>;
		/// @brief Decrypts the total capacity across all chunks.
		FDecryptFn<int32> MaxElements = DecryptIdentity<int32>;
		/// @brief Decrypts the chunk table capacity.
		FDecryptFn<int32> MaxChunks = DecryptIdentity<int32>;
		/// @brief Decrypts the allocated chunk count.
		FDecryptFn<int32> NumChunks = DecryptIdentity<int32>;

		/// @brief Hooks for fields within a single FUObjectItem.
		struct FUObjectItemCallbacks
		{
			/// @brief Decrypts the UObject pointer within an item.
			FDecryptFn<uintptr_t> Object = DecryptIdentity<uintptr_t>;
		} FUObjectItem;
	} ChunkedObjects;
};

namespace MD7::Globals
{
	/// @brief Active value decryption hooks.
	extern FDecryptCallbacks GDecryptCallbacks;
}
