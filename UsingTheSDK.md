# Using the SDK

## 1. Adding the SDK to your project

1. Copy the generated `CppSDK` folder into your project.
2. Include `SDK.hpp` to get everything, or include single package headers
   for much faster compile times.
3. Compile `SDK/Basic.cpp`, plus every `SDK/<Package>_functions.cpp` whose functions you call.
4. Build with **C++20**. clang and gcc are both supported.

## 2. The accessors

There are six functions that connect the SDK to the running process. The dumper generates default implemention for all six functions in `SDK/Basic.cpp`, so an unmodified SDK builds and runs as generated.

```c++
uintptr_t           InSDKUtils::GetImageBase();
uintptr_t           InSDKUtils::GetGNames();
TUObjectArray*      InSDKUtils::GetGObjects();
std::string         InSDKUtils::GetNameByIndex(int32 Index);
const FUObjectItem* InSDKUtils::GetObjectItemByIndex(int32 Index);
UObject*            InSDKUtils::GetObjectByIndex(int32 Index);
```

### 2.1 What each default does

`GetImageBase()` locates the module that every `Offsets::` value is relative to, searching the
loaded images for `EngineInfo::UnrealModuleName` (`dl_iterate_phdr` on Android, the dyld image list
on iOS). What it returns differs by platform, because the dumper measures offsets differently on
each:

| Platform | Returned value | Consequence |
| --- | --- | --- |
| Android | load address of the UE library | `Offsets::` are module-relative |
| iOS | ASLR slide of the UE executable | `Offsets::` are un-slid virtual addresses |

The remaining five follow the layout recorded at dump time:

| Function | Generated behaviour |
| --- | --- |
| `GetGNames` | adds `Offsets::GNames` to the image base, dereferencing it when the dumper found a pointer rather than the container itself |
| `GetGObjects` | adds `Offsets::GObjects` to the image base, dereferencing it when the dumper found a pointer rather than the container itself |
| `GetObjectItemByIndex` | gets the `FUObjectItem` at an index from `FFixedUObjectArray` or `FChunkedUObjectArray`, or `nullptr` when the index is out of range |
| `GetObjectByIndex` | returns that item's `FUObjectItem::GetObject()`, the getter of its `Object` field (see 2.3) |
| `GetNameByIndex` | decodes a legacy `TNameEntryArray` entry or an `FNamePool` entry; returns an empty string for an index past the array's element count, or in a pool block that was never allocated, whenever the dumper located that count. `Index` is the decoded comparison index, as `FName::GetComparisonIndex()` returns it |

A game that resolves these differently can be
accommodated by manually editing those functions.

### 2.2 When the defaults are not enough

If a game encrypts `GNames`, `GObjects`, `GEngine`, `GWorld`, the name chunk/entry addresses, the
object chunk addresses, or the name characters themselves, the default
accessors above can't read them — they only know how to read plain values. For each of those,
there's a matching function in a second namespace, `DecryptionUtils`, next to `InSDKUtils`:

| Function | Decrypts |
| --- | --- |
| `DecryptGNames(uintptr_t)` / `DecryptGObjects(uintptr_t)` | the two global pointers |
| `DecryptGEngine(uintptr_t)` / `DecryptGWorld(uintptr_t)` | the `GEngine`/`GWorld` static offsets used by `UEngine::GetEngine()`/`UWorld::GetWorld()` |
| `DecryptFNameChunk(uintptr_t, int32)` / `DecryptFNameEntry(uintptr_t, int32)` | the name container's chunk/block table and its entries |
| `DecryptFNameStringAddr(uintptr_t)` | where an entry's characters actually live, for pools that store them out of line rather than inline after the header |
| `DecryptObjectsChunk(uintptr_t, int32)` | the chunk address within object array, indexed by its slot |
| `DecryptFNameUTF8/16/32(CharT*, int32)` | the name characters, in place |

Each one does nothing by default. To use one, set
the matching `Settings.CppGenerator.DecryptionUtils.DecryptXFuncBody` in your profile's
`OverrideSettings` (same mechanism as 2.3 below) to a string of real C++ — it gets compiled
straight into the generated SDK, not interpreted:

```c++
Settings.CppGenerator.DecryptionUtils.DecryptFNameUTF8FuncBody = R"({
    for (int32_t i = 0; i < Len; i++)
        Data[i] ^= 0x5A;
})";
```

Once set, every SDK generated for that game decrypts the value on its own. See [Dumper/Profile/CustomProfiles/](Dumper/Profile/CustomProfiles/) for
real examples.

The `UObject` pointer inside each `FUObjectItem` is an engine field, so it has no function here:
set the body of `FUObjectItem::GetObject()` with
`Settings.CppGenerator.EngineFieldAccessors.<Fixed|Chunked>Objects.FUObjectItem.Object` (see 2.3).
The body runs inside the item, so it can read `Object` and, when a game spreads the pointer across
the item, the other fields through `this`.

For example, an item that keeps the pointer's high half in `Object` and its low half in a
`uint32` at +0x8:

```c++
// OverrideDecryptCallbacks: how the dumper reads it; Address is where the item's Object field is
Callbacks.ChunkedObjects.FUObjectItem.Object = [](const FDecryptContext<uintptr_t>& Context) -> uintptr_t
{
    const uint64 High = Context.RawValue & 0xFFFFFFFF00000000ULL;
    const uint64 Low  = MD7::Globals::GMemory->Read<uint32>(Context.Address + 0x8);
    return High | Low;
};

// OverrideSettings: how the SDK reads it; the body runs as a const member of FUObjectItem
Settings.CppGenerator.EngineFieldAccessors.ChunkedObjects.FUObjectItem.Object = R"({
    const uint64 High = reinterpret_cast<uint64>(Object) & 0xFFFFFFFF00000000ULL;
    const uint64 Low  = *reinterpret_cast<const uint32*>(reinterpret_cast<const uint8*>(this) + 0x8);
    return reinterpret_cast<class UObject*>(High | Low);
})";
```

A pointer that is only encoded, such as one XORed with a key, needs nothing but `Object`:
`return reinterpret_cast<class UObject*>(reinterpret_cast<uint64>(Object) ^ Key);`. Use
`FixedObjects` instead of `ChunkedObjects` for a game with a fixed object array.

### 2.3 Engine fields behind getters

Every engine field that has a decryption hook in `FDecryptCallbacks` is generated as a `private`
member, so it is read only through an inline getter. By default a getter returns the field as
stored. A game that encrypts the field supplies the getter's body, and every use in the SDK
decrypts it. That includes the predefined functions (`GetFullName`, `IsA`, `GetFunction`…), the
`TestSuit`, and your own code.

| SDK type | Field → getter |
| --- | --- |
| `FName` | `ComparisonIndex` → `GetComparisonIndex()`, `Number` → `GetNumber()` |
| `UObject` | `Flags` → `GetFlags()`, `Index` → `GetIndex()`, `Class` → `GetClass()`, `Outer` → `GetOuter()` |
| `FWeakObjectPtr` | `ObjectIndex` → `GetObjectIndex()`, `ObjectSerialNumber` → `GetObjectSerialNumber()` |
| `UStruct` | `SuperStruct` → `GetSuperStruct()`, `Children` → `GetChildren()`, `ChildProperties` → `GetChildProperties()`, `Size` → `GetSize()`, `MinAlignment` → `GetMinAlignment()` |
| `UClass` | `CastFlags` → `GetCastFlags()`, `ClassDefaultObject` → `GetClassDefaultObject()`, `ImplementedInterfaces` → `GetImplementedInterfaces()` |
| `UFunction` | `FunctionFlags` → `GetFunctionFlags()` and `SetFunctionFlags(Value)`, `NumParams` → `GetNumParams()`, `ParamSize` → `GetParamSize()`, `ExecFunction` → `GetExecFunction()` |
| `FProperty` / `UProperty` | `ArrayDim` → `GetArrayDim()`, `ElementSize` → `GetElementSize()`, `PropertyFlags` → `GetPropertyFlags()`, `Offset` → `GetOffset()` |
| `TNameEntryArray`, `FNameEntry` | `NumElements` → `GetNumElements()`, `Index` → `GetIndex()` |
| `FNamePool`, `FNameEntry` | `MaxChunkIndex` → `GetMaxChunkIndex()`, `ByteCursor` → `GetByteCursor()`, `Header` → `GetHeader()` |
| `TUObjectArray` | `Objects` → `GetObjects()`, `NumElements` → `GetNumElements()`, `MaxElements` → `GetMaxElements()`, plus `MaxChunks` → `GetMaxChunks()` and `NumChunks` → `GetNumChunks()` for a chunked array |
| `FUObjectItem` | `Object` → `GetObject()` |

A getter exists only where the dumper found its field. The bodies live in their own settings
namespace, `Settings.CppGenerator.EngineFieldAccessors`, laid out like `FDecryptCallbacks`, so a profile
sets the SDK body next to the hook it mirrors:

```c++
// OverrideDecryptCallbacks: how the dumper reads it
Callbacks.UObject.Index = [](const FDecryptContext<int32>& Context) -> int32
{
    return Context.RawValue ^ 0x5A5A5A5A;
};

// OverrideSettings: how the SDK reads it; the body runs as a const member of UObject
Settings.CppGenerator.EngineFieldAccessors.UObject.Index = R"({
    return Index ^ 0x5A5A5A5A;
})";
```

`UFunction.SetFunctionFlags` is the setter's body, which receives `Value` and must store it
encrypted. The generated functions use it to mark a call native for one `ProcessEvent`.

The layout assertions still check every private field. Each such type declares
`template<typename> friend struct TLayoutAsserts;`, and its assertions run inside a
`TLayoutAsserts<Type>` specialization.

### 2.4 Overriding a default permanently

Every override lives under `GSettings.CppGenerator`, grouped by which generated namespace it belongs
to:

`InSDKUtils`

- `.GetImageBaseFuncBody`
- `.GetGNamesFuncBody`
- `.GetGObjectsBody`
- `.GetNameByIndexFuncBody`
- `.GetObjectItemByIndexFuncBody`
- `.GetObjectByIndexFuncBody`

`DecryptionUtils`

- `.DecryptGNamesFuncBody`
- `.DecryptGObjectsFuncBody`
- `.DecryptGEngineFuncBody`
- `.DecryptGWorldFuncBody`
- `.DecryptFNameChunkFuncBody`
- `.DecryptFNameEntryFuncBody`
- `.DecryptFNameStringAddrFuncBody`
- `.DecryptObjectsChunkFuncBody`
- `.DecryptFNameUTF8FuncBody`
- `.DecryptFNameUTF16FuncBody`
- `.DecryptFNameUTF32FuncBody`

`EngineFieldAccessors` (getter bodies, see 2.3)

- `.FName.CompIdx`, `.FName.Number`
- `.UObject.Flags`, `.UObject.Index`, `.UObject.Class`, `.UObject.Outer`
- `.WeakObjectPtr.ObjectIndex`, `.WeakObjectPtr.ObjectSerialNumber`
- `.UStruct.SuperStruct`, `.UStruct.Children`, `.UStruct.ChildProperties`, `.UStruct.Size`, `.UStruct.MinAlignment`
- `.UClass.CastFlags`, `.UClass.ClassDefaultObject`, `.UClass.ImplementedInterfaces`
- `.UFunction.FunctionFlags`, `.UFunction.SetFunctionFlags`, `.UFunction.NumParams`, `.UFunction.ParamSize`, `.UFunction.ExecFunction`
- `.Property.ArrayDim`, `.Property.ElementSize`, `.Property.PropertyFlags`, `.Property.Offset_Internal`
- `.NameArray.NumElements`, `.NameArray.FNameEntry.Index`
- `.NamePool.MaxChunkIndex`, `.NamePool.ByteCursor`, `.NamePool.FNameEntry.Header`
- `.FixedObjects.Objects`, `.FixedObjects.NumObjects`, `.FixedObjects.MaxObjects`, `.FixedObjects.FUObjectItem.Object`
- `.ChunkedObjects.Objects`, `.ChunkedObjects.NumElements`, `.ChunkedObjects.MaxElements`, `.ChunkedObjects.MaxChunks`, `.ChunkedObjects.NumChunks`, `.ChunkedObjects.FUObjectItem.Object`

all in [Dumper/Settings.h](Dumper/Settings.h). Setting one replaces that
body in every SDK generated afterwards, which is the better option than re-editing a regenerated file.
An empty setting keeps the generated default.

## 3. Using the SDK

### 3.1 Engine build info

`EngineInfo` records what the SDK was generated against, so code can pin itself to that build
instead of failing obscurely against another one:

```c++
/* Fails the build rather than at runtime if the SDK is regenerated from a different engine. */
static_assert(SDK::EngineInfo::EngineMajor == 4 && SDK::EngineInfo::EngineMinor == 27,
              "Written against UE 4.27 - review before using an SDK from another build.");

/* Branch at compile time on features that moved between versions. */
if constexpr (SDK::EngineInfo::EngineMajor >= 5)
{
    // UE5-only paths
}

/* Needed when reading a TCHAR buffer yourself: 2 for char16_t, 4 for a 4-byte wchar_t. */
const SDK::int32 BytesPerChar = SDK::EngineInfo::TCharSize;
```

Logging it on startup makes an SDK/build mismatch obvious, which otherwise looks like bad offsets:

```c++
printf("SDK built for %s (%s), TCHAR=%d bytes\n",
       SDK::EngineInfo::EngineVersion,
       SDK::EngineInfo::UnrealModuleName,
       SDK::EngineInfo::TCharSize);
```

### 3.2 Retrieving instances

```c++
SDK::UObject* Obj1 = SDK::UObject::FindObject<SDK::UObject>("ClassName Package.Outer.ObjectName");
SDK::UObject* Obj2 = SDK::UObject::FindObjectFast<SDK::UObject>("ObjectName");

/* No offset required, these replace GWorld/GEngine */
SDK::UWorld*  World  = SDK::UWorld::GetWorld();
SDK::UEngine* Engine = SDK::UEngine::GetEngine();
```

### 3.3 Calling functions

```c++
/* Non-static functions need an instance */
float OutX, OutY;
MyController->GetMousePosition(&OutX, &OutY);

/* Static functions are called on their DefaultObject automatically */
SDK::FName Name = SDK::UKismetStringLibrary::Conv_StringToName(L"DemoNetDriver");
```

### 3.4 Checking a UObject's type

```c++
/* Fastest, but limited to base types */
const bool bIsActor = Obj->IsA(SDK::EClassCastFlags::Actor);

/* Ideal for native classes */
const bool bIsPawn = Obj->IsA(SDK::APawn::StaticClass());

/* Works for every class, including Blueprint classes */
const bool bIsBP = Obj->IsA(SDK::ABP_Pawn_C::StaticName());
```

### 3.5 Casting

Unreal relies heavily on inheritance, so base-class pointers often hold child instances. Check the
type before casting:

```c++
if (MyController->Pawn->IsA(SDK::AGameSpecificPawn::StaticClass()))
{
    SDK::AGameSpecificPawn* Pawn = static_cast<SDK::AGameSpecificPawn*>(MyController->Pawn);
    Pawn->GameSpecificVariable = 30;
}
```

### 3.6 Reading engine fields

Core engine fields are read through their getters (see 2.3), never directly:

```c++
SDK::UClass*  Class = Obj->GetClass();
SDK::UObject* Outer = Obj->GetOuter();
SDK::int32    Index = Obj->GetIndex();

for (const SDK::UStruct* Struct = Class; Struct; Struct = Struct->GetSuperStruct())
    printf("%s (0x%X bytes)\n", Struct->GetName().c_str(), Struct->GetSize());
```

### 3.7 Iterating GObjects

```c++
SDK::TUObjectArray* GObjects = SDK::InSDKUtils::GetGObjects();

for (SDK::int32 i = 0; i < GObjects->Num(); i++)
{
    SDK::UObject* Obj = SDK::InSDKUtils::GetObjectByIndex(i);

    if (!Obj || Obj->IsDefaultObject())
        continue;

    if (Obj->IsA(SDK::EClassCastFlags::Pawn))
        printf("%s\n", Obj->GetFullName().c_str());
}
```

## 4. Code

An injected library that walks the persistent level:

```c++
#include <pthread.h>
#include <unistd.h>

#include "SDK/Engine_classes.hpp"

// Basic.cpp and Engine_functions.cpp are compiled into this library

static void* MainThread(void*)
{
    /* Give the engine time to initialise before touching GObjects */
    sleep(20);

    /* Worth logging first: if the base is 0 the module was not found under
       EngineInfo::UnrealModuleName, and every offset below it would be meaningless. */
    printf("SDK built for %s, module %s, image base 0x%lx\n",
           SDK::EngineInfo::EngineVersion,
           SDK::EngineInfo::UnrealModuleName,
           (unsigned long)SDK::InSDKUtils::GetImageBase());

    SDK::UWorld* World = SDK::UWorld::GetWorld();
    if (!World || !World->PersistentLevel)
        return nullptr;

    /* Every pointer along a chain should be null-checked */
    SDK::APlayerController* Controller = World->OwningGameInstance->LocalPlayers[0]->PlayerController;

    SDK::TArray<SDK::AActor*>& Actors = World->PersistentLevel->Actors;

    for (SDK::AActor* Actor : Actors)
    {
        if (!Actor || !Actor->IsA(SDK::EClassCastFlags::Pawn))
            continue;

        SDK::APawn* Pawn = static_cast<SDK::APawn*>(Actor);
        // Use Pawn here
    }

    return nullptr;
}

__attribute__((constructor)) static void OnLoad()
{
    pthread_t Thread;
    pthread_create(&Thread, nullptr, MainThread, nullptr);
}
```

## 5. Validating the generated SDK

Every dump also produces `CppSDK/TestSuit/`, a small project you build and load into the same
running game. The `TestSuit` purpose is to check that the SDK's layout is internally consistent — every
`sizeof`/`alignof`/`offsetof` is checked at compile time, and also checks that the layout actually matches what's really in the game's memory at runtime by running a series of checks, in order, and logs each one under the `MD7TestSuit` tag:

| Check | What it looks for |
| --- | --- |
| Module & Offsets | The game's base address was found, and every offset points at real memory |
| GObjects | The object list was found and its object count looks right |
| Object Iteration | A sample of objects have normal, readable names |
| FNames | Name lookups work, and both ways of looking up a name agree |
| Classes & Hierarchy | Engine classes can be found by name, type checks work, and class inheritance resolves |
| Implemented Interfaces | `UClass::ImplementedInterfaces` reads as an array, and every entry is an interface class |
| Outer Chains | Every object's owner chain ends properly instead of looping or going nowhere |
| Engine Globals | The engine and world objects, if found, are valid |
| Engine Accessors | `UEngine::GetEngine()` and `UWorld::GetWorld()` return live objects, with and without the static offsets |
| Level Actors | `ULevel::Actors` holds actors of that level, and every live actor of a level is listed in it |
| Data Tables | `UDataTable::RowMap` reads as a map, and every row has a name and readable row data |
| ProcessEvent | `UFunction::NumParams` and `ParamSize` match `Add_IntInt`, and calling it through `ProcessEvent` returns the right sum, which proves the vtable index |

A failed check is logged as one `[FAIL]` line rather than crashing the run. The log ends with
either `ALL N CHECKS PASSED` or `N OF M CHECKS FAILED`. If the engine isn't ready within 180
seconds, the `TestSuit` logs that there is nothing to validate and runs no checks.

The checks start `GSettings.CppGenerator.TestSuitStartDelay` seconds (90 by default) after the
`TestSuit` loads, so a game it was injected into at launch has time to load its first level and data
tables. Time spent waiting for the engine counts toward it. To change it for one build without a new
dump, configure with `-DMD7_START_DELAY=<seconds>`.

- **Android** — build with `TestSuit/build.sh` (or `build.cmd` on Windows) to get a `.so`. Clean
  up with `clean.sh`/`clean.cmd`.
- **iOS** — `TestSuit/build.sh` asks whether you want a standalone `.dylib` or a Theos tweak; for
  a tweak, it can also install it onto a device over SSH once it's built (needs `$THEOS` set).
  `clean.sh` removes both the build output and any Theos files.

The Android and iOS build scripts ask whether to compile the full SDK or only its core: the
sources the `TestSuit` calls into (`Basic.cpp`, `CoreUObject_functions.cpp`,
`Engine_functions.cpp`). Core builds far faster, because it skips the function bodies of every
other package. It still checks every layout assertion, since `Validate.cpp` includes every header.
Set `MD7_SDK_BUILD=core` or `full` to answer it from another script.

`TestSuit` only proves the generated SDK is correct.

Turn this off with `GSettings.CppGenerator.bGenerateSDKCompilationTest` (on by default).

## Notes

- Everything lives in `namespace SDK`, configurable via `CppGenerator::SDKNamespaceName`.
- A failing `static_assert` from `Assertions.inl` means the dumped layout disagrees with the
  compiler, so memory reads/writes would land on the wrong bytes. The checks are controlled by
  `Debug::bGenerateAssertionFile` and the two `Debug::bGenerateInlineAssertionsFor*` flags in
  [Dumper/Settings.h](Dumper/Settings.h); with all three off, no assertions are emitted at all.
  Turning them off only stops the compiler reporting the disagreement, and the offsets may still be
  wrong. Use it to get a build moving rather than to resolve the failure.
- `TWeakObjectPtr::Get()`/`IsValid()` compare the pointer's serial number with its object item's
  when the dumper found `FUObjectItem::SerialNumber` (and `GetObjectByIndex` is not overridden), so
  a pointer whose object was destroyed and whose slot was reused returns `nullptr`. Without it they
  only check that the index resolves to an object.
- An intrusive `TOptional<T>` (one that stores no separate set flag) supports `IsSet()` only for
  pointer types, where unset is `nullptr`. For other types, read `GetValueRef()` and test it
  yourself.
- `EngineInfo` records what the dump was taken against: `EngineMajor`/`Minor`/`Patch`, the full
  `EngineVersion` string, `TCharSize` (2 for `char16_t`, 4 for a 4-byte `wchar_t`) and
  `UnrealModuleName`. Useful for gating code on an engine version, and for confirming an SDK
  belongs to the build you are attached to.
