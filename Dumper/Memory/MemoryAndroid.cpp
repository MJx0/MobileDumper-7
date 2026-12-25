#ifdef __ANDROID__

#include "MemoryAndroid.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <linux/futex.h>
#include <mutex>
#include <sys/syscall.h>
#include <thread>
#include <vector>

#include <fcntl.h>

#include <KittyMemoryEx/KittyScanner.hpp>

#include "../Settings.h"
#include "../Utils/Logger.h"

namespace ThreadParking
{
	// Real-time signal that parks a thread until the dumper releases it. Real-time signals are queued,
	// and nothing in the target is expected to claim one this high.
	int ParkSignal()
	{
		return SIGRTMAX - 3;
	}

	constexpr int kParkTimeoutMs = 3000;

	// 1 while threads must stay parked, 0 once they may continue. Doubles as the futex word.
	std::atomic<int32_t> GParkHold{0};

	// Threads currently inside the park handler.
	std::atomic<int32_t> GParkedCount{0};

	// Only async-signal-safe calls: atomics and futex.
	void ParkHandler(int)
	{
		const int SavedErrno = errno;

		GParkedCount.fetch_add(1, std::memory_order_acq_rel);

		while (GParkHold.load(std::memory_order_acquire) != 0)
			syscall(SYS_futex, reinterpret_cast<int32_t*>(&GParkHold), FUTEX_WAIT_PRIVATE, 1, nullptr, nullptr, 0);

		GParkedCount.fetch_sub(1, std::memory_order_acq_rel);

		errno = SavedErrno;
	}

	void InstallParkHandler()
	{
		static std::once_flag Once;

		std::call_once(Once, []
		{
			struct sigaction Action = {};
			Action.sa_handler       = ParkHandler;
			Action.sa_flags         = SA_RESTART;
			sigemptyset(&Action.sa_mask);
			sigaction(ParkSignal(), &Action, nullptr);
		});
	}

	bool WaitForParkedCount(int32_t Expected, bool bAtLeast)
	{
		const auto Deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kParkTimeoutMs);

		while (std::chrono::steady_clock::now() < Deadline)
		{
			const int32_t Parked = GParkedCount.load(std::memory_order_acquire);
			if (bAtLeast ? Parked >= Expected : Parked <= Expected)
				return true;

			std::this_thread::sleep_for(std::chrono::microseconds(200));
		}

		return false;
	}

	/// @brief Thread ids of this process other than the caller and the main (UI) thread.
	std::vector<pid_t> GetOtherThreadIds()
	{
		std::vector<pid_t> Tids;

		DIR* Dir = opendir("/proc/self/task");
		if (!Dir)
			return Tids;

		const pid_t Self = static_cast<pid_t>(syscall(SYS_gettid));
		const pid_t Main = getpid();

		while (const dirent* Entry = readdir(Dir))
		{
			const pid_t Tid = static_cast<pid_t>(std::atoi(Entry->d_name));

			if (Tid > 0 && Tid != Self && Tid != Main)
				Tids.push_back(Tid);
		}

		closedir(Dir);
		return Tids;
	}
}

FMemoryAndroid::~FMemoryAndroid()
{
	if (ProcMemFd >= 0)
	{
		::close(ProcMemFd);
		ProcMemFd = -1;
	}
}

bool FMemoryAndroid::Initialize()
{
	return RefreshMemory();
}

void FMemoryAndroid::SuspendTarget()
{
	if (bIsSuspended || ProcessId <= 0)
		return;

	// Stopping our own process would stop the dumper too, so every other thread is parked instead.
	// The main thread keeps running so the app stays responsive to the system.
	if (ProcessId == getpid())
	{
		ThreadParking::InstallParkHandler();

		ThreadParking::GParkHold.store(1, std::memory_order_release);

		const std::vector<pid_t> Tids = ThreadParking::GetOtherThreadIds();
		int32_t Signalled             = 0;

		for (const pid_t Tid : Tids)
		{
			if (syscall(SYS_tgkill, ProcessId, Tid, ThreadParking::ParkSignal()) == 0)
				Signalled++;
		}

		// A thread that blocks the signal never parks; the rest are enough to quiet the target.
		const bool bAllParked = ThreadParking::WaitForParkedCount(Signalled, true);

		bIsSuspended = true;
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Suspended {} of {} game thread(s).\n", ThreadParking::GParkedCount.load(), Signalled);

		if (!bAllParked)
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "SuspendTarget: {} thread(s) did not park in time and keep running.\n", Signalled - ThreadParking::GParkedCount.load());

		if (!MemoryRegionsCache.empty())
			RefreshMemory();

		return;
	}

	if (kill(ProcessId, SIGSTOP) != 0)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "Failed to suspend process {}: {}\n", ProcessId, strerror(errno));
		return;
	}

	bIsSuspended = true;
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Suspended process {}.\n", ProcessId);

	// While running, the game can map new memory, which a stale region snapshot would report as unreadable.
	if (!MemoryRegionsCache.empty())
		RefreshMemory();
}

void FMemoryAndroid::ResumeTarget()
{
	if (!bIsSuspended)
		return;

	if (ProcessId == getpid())
	{
		ThreadParking::GParkHold.store(0, std::memory_order_release);
		syscall(SYS_futex, reinterpret_cast<int32_t*>(&ThreadParking::GParkHold), FUTEX_WAKE_PRIVATE, INT32_MAX, nullptr, nullptr, 0);

		if (!ThreadParking::WaitForParkedCount(0, false))
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "ResumeTarget: {} thread(s) are still leaving the park handler.\n", ThreadParking::GParkedCount.load());

		bIsSuspended = false;
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Resumed game threads.\n");
		return;
	}

	if (kill(ProcessId, SIGCONT) != 0)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "Failed to resume process {}: {}\n", ProcessId, strerror(errno));
		return;
	}

	bIsSuspended = false;
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Resumed process {}.\n", ProcessId);
}

bool FMemoryAndroid::IsTargetAlive() const
{
	if (ProcessId <= 0)
		return false;

	char StatPath[32];
	std::snprintf(StatPath, sizeof(StatPath), "/proc/%d/stat", static_cast<int>(ProcessId));

	FILE* Stat = std::fopen(StatPath, "r");
	if (!Stat)
		return false;

	char Line[512] = {};
	const bool bRead = std::fgets(Line, sizeof(Line), Stat) != nullptr;
	std::fclose(Stat);

	// The comm field may contain spaces or ')', so the state is the first field after the last ')'.
	const char* CommEnd = bRead ? std::strrchr(Line, ')') : nullptr;
	if (!CommEnd || CommEnd[1] != ' ')
		return true;

	// A killed process lingers as a zombie until reaped, and kill(pid, 0) still succeeds on it.
	const char State = CommEnd[2];
	return State != 'Z' && State != 'X';
}

int FMemoryAndroid::GetProcessID() const
{
	return ProcessId;
}

std::string FMemoryAndroid::GetProcessName() const
{
	return ProcessRealName.empty() ? KittyMemMgr.processName() : ProcessRealName;
}

bool FMemoryAndroid::RefreshMemory()
{
	const std::lock_guard<std::mutex> Lock(RelocCacheMutex);
	RelocCacheBlocks.clear();
	RelocCacheLru.clear();
	RelocCacheBytes.clear();
	RelocCacheBytes.shrink_to_fit();

	{
		const std::lock_guard<std::mutex> ForcedLock(ForcedReadMutex);
		ForcedReadCache.clear();
	}

	KittyMemMgr.initialize(ProcessId, KittyMemOp, false);

	PtrValidator.setPID(ProcessId);
	PtrValidator.setUseCache(true);

	auto AllMaps = KittyMemoryEx::getAllMaps(KittyMemMgr.processID());
	MemoryRegionsCache.clear();
	MemoryRegionsCache.reserve(AllMaps.size());
	for (const auto& it : AllMaps)
	{
		MemRegionInfo Region{it.pathname, it.startAddress, it.endAddress, it.offset, it.readable, it.writeable, it.executable};
		MemoryRegionsCache.push_back(Region);
	}

	return PtrValidator.cachedRegions().size() > 0 && MemoryRegionsCache.size() > 0;
}

bool FMemoryAndroid::IsMemoryAccessOk() const
{
	if (!PtrValidator.cachedRegions().empty() && !MemoryRegionsCache.empty())
	{
		uintptr_t ProgramBase = KittyMemMgr.elfScanner.getProgramElf().base();
		if (!ProgramBase)
			return false;

		uint32_t Word = 0;
		return ReadBytes(ProgramBase, &Word, sizeof(Word)) > 0;
	}

	return false;
}

bool FMemoryAndroid::IsValidAddress(uintptr_t Address) const
{
	return PtrValidator.isPtrReadable(Address);
}

bool FMemoryAndroid::IsAddressReadable(uintptr_t Address, size_t Size) const
{
	if (PtrValidator.isPtrReadable(Address, Size))
		return true;

	return ProbeUnreadableMapping(Address, Size);
}

bool FMemoryAndroid::ProbeUnreadableMapping(uintptr_t Address, size_t Size) const
{
	if (Address == 0 || Size == 0)
		return false;

	Address = KittyUtils::untagPointer(Address);

	const MemRegionInfo Region = GetAddressRegionInfo(Address);
	if (!Region.IsValid() || Region.GetEnd() < Address + Size)
		return false;

	// Only write-only mappings get probed; anything else keeps the plain maps verdict.
	if (Region.IsReadable() || !Region.IsWriteable())
		return false;

	const size_t PageMask = GetPageSize() - 1;
	if (PageMask == 0)
		return false;

	const uintptr_t Page = Address & ~static_cast<uintptr_t>(PageMask);

	{
		const std::lock_guard<std::mutex> Lock(ForcedReadMutex);
		const auto It = ForcedReadCache.find(Page);
		if (It != ForcedReadCache.end())
			return It->second;
	}

	uint8_t Probe[sizeof(uintptr_t)] = {};
	const size_t ProbeLen            = Size < sizeof(Probe) ? Size : sizeof(Probe);
	const bool bReadable             = ReadViaProcMem(Address, Probe, ProbeLen) == ProbeLen;

	{
		const std::lock_guard<std::mutex> Lock(ForcedReadMutex);
		ForcedReadCache[Page] = bReadable;
	}

	return bReadable;
}

size_t FMemoryAndroid::ReadViaProcMem(uintptr_t Address, void* Buffer, size_t Size) const
{
	if (Address == 0 || !Buffer || Size == 0)
		return 0;

	const std::lock_guard<std::mutex> Lock(ProcMemMutex);

	if (ProcMemFd < 0)
	{
		char Path[64] = {};
		std::snprintf(Path, sizeof(Path), "/proc/%d/mem", static_cast<int>(ProcessId));

		ProcMemFd = ::open(Path, O_RDONLY | O_CLOEXEC);
		if (ProcMemFd < 0)
			return 0;
	}

	const ssize_t Got = ::pread(ProcMemFd, Buffer, Size, static_cast<off_t>(Address));
	return Got > 0 ? static_cast<size_t>(Got) : 0;
}

bool FMemoryAndroid::IsAddressWriteable(uintptr_t Address, size_t Size) const
{
	return PtrValidator.isPtrWritable(Address, Size);
}

bool FMemoryAndroid::IsAddressExecutable(uintptr_t Address, size_t Size) const
{
	return PtrValidator.isPtrExecutable(Address, Size);
}

MemRegionInfo FMemoryAndroid::GetAddressRegionInfo(uintptr_t Address) const
{
	if (Address == 0)
		return {};

	Address = KittyUtils::untagPointer(Address);

	auto it = std::lower_bound(MemoryRegionsCache.begin(),
	                           MemoryRegionsCache.end(),
	                           Address,
	                           [](const MemRegionInfo& M, uintptr_t Val)
	{ return M.GetEnd() <= Val; });

	if (it != MemoryRegionsCache.end() && Address >= it->GetStart() && Address < it->GetEnd())
	{
		return *it;
	}

	return {};
}

size_t FMemoryAndroid::ReadBytes(uintptr_t Address, void* Buffer, size_t Size) const
{
	if (Address == 0 || Buffer == nullptr || Size == 0)
		return 0;

	const size_t PageSize = GetPageSize();

	uintptr_t Current = Address;
	size_t Remaining  = Size;
	size_t TotalRead  = 0;

	while (Remaining > 0)
	{
		const size_t PageOffset = Current & (PageSize - 1);
		const size_t ChunkSize  = std::min(Remaining, PageSize - PageOffset);

		const size_t BytesRead = KittyMemMgr.readMem(Current,
		                                             static_cast<uint8_t*>(Buffer) + TotalRead,
		                                             ChunkSize);

		size_t ChunkTotal = BytesRead;

		// The syscall path refuses write-only mappings; /proc/<pid>/mem does not
		if (KittyMemOp != EK_MEM_OP_IO && ChunkTotal != ChunkSize)
			ChunkTotal += ReadViaProcMem(Current + ChunkTotal, static_cast<uint8_t*>(Buffer) + TotalRead + ChunkTotal, ChunkSize - ChunkTotal);

		TotalRead += ChunkTotal;

		// Stop if this chunk wasn't completely readable.
		if (ChunkTotal != ChunkSize)
			break;

		Current   += ChunkSize;
		Remaining -= ChunkSize;
	}

	return TotalRead;
}

bool FMemoryAndroid::WriteBytes(uintptr_t Address, const void* Buffer, size_t Size) const
{
	return KittyMemMgr.writeMem(Address, const_cast<void*>(Buffer), Size) == Size;
}

bool FMemoryAndroid::ReadRelocationPointer(uintptr_t Slot, uintptr_t& Out) const
{
	uintptr_t Stored = 0;
	if (!ReadRelocationSlot(Slot, Stored))
		return false;
	if (Stored == 0 || !IsAddressReadable(Stored))
		return false;

	Out = Stored;
	return true;
}

bool FMemoryAndroid::ReadRelocationSlot(uintptr_t Slot, uintptr_t& Out) const
{
	const uintptr_t Base = Slot & ~static_cast<uintptr_t>(kRelocCacheBlockSize - 1);
	const size_t Offset  = static_cast<size_t>(Slot - Base);

	// A word straddling two blocks takes the uncached path. Serving it would
	// mean splicing a second block in, and the halves could come from reads
	// taken at different moments - the one way this cache could answer with
	// bytes that never existed together.
	if (Offset + sizeof(uintptr_t) > kRelocCacheBlockSize)
		return ReadBytes(Slot, &Out, sizeof(Out));

	const std::lock_guard<std::mutex> Lock(RelocCacheMutex);

	if (RelocCacheBlocks.empty())
	{
		RelocCacheBlocks.resize(kRelocCacheBlockCount);
		RelocCacheBytes.resize(kRelocCacheBlockCount * kRelocCacheBlockSize);
		RelocCacheLru.clear();
		RelocCacheLru.reserve(kRelocCacheBlockCount);
	}

	// Most recent first, and the harvester walks slots in address order, so the
	// block wanted is nearly always the one at the front.
	for (size_t i = 0; i < RelocCacheLru.size(); ++i)
	{
		const size_t Index = RelocCacheLru[i];
		if (!RelocCacheBlocks[Index].bValid || RelocCacheBlocks[Index].Base != Base)
			continue;

		std::rotate(RelocCacheLru.begin(), RelocCacheLru.begin() + static_cast<ptrdiff_t>(i), RelocCacheLru.begin() + static_cast<ptrdiff_t>(i) + 1);
		if (!RelocCacheBlocks[Index].bReadable)
			return false;
		std::memcpy(&Out, RelocCacheBytes.data() + Index * kRelocCacheBlockSize + Offset, sizeof(Out));
		return true;
	}

	// Miss. Reuse the least recently used entry once the cache is full, so the
	// footprint is fixed at kRelocCacheBlockCount blocks however many slots are asked
	// about.
	size_t Index = 0;
	if (RelocCacheLru.size() < kRelocCacheBlockCount)
	{
		Index = RelocCacheLru.size();
		RelocCacheLru.insert(RelocCacheLru.begin(), static_cast<uint8_t>(Index));
	}
	else
	{
		Index = RelocCacheLru.back();
		RelocCacheLru.pop_back();
		RelocCacheLru.insert(RelocCacheLru.begin(), static_cast<uint8_t>(Index));
	}

	uint8_t* Block = RelocCacheBytes.data() + Index * kRelocCacheBlockSize;
	const bool bOk = ReadBytes(Base, Block, kRelocCacheBlockSize);

	RelocCacheBlocks[Index].Base      = Base;
	RelocCacheBlocks[Index].bValid    = true;
	RelocCacheBlocks[Index].bReadable = bOk;

	// A failed block is remembered rather than retried. kRelocCacheBlockSize is at or
	// below the target's page size and the block is aligned to it, so the block
	// lies wholly inside one mapping or wholly outside: "this block cannot be
	// read" is therefore exactly "this slot cannot be read", not an approximation
	// of it. Over half of all slot resolutions fail, so retrying them would leave
	// most of the syscalls in place.
	if (!bOk)
		return false;

	std::memcpy(&Out, Block + Offset, sizeof(Out));
	return true;
}

// ── Module operations ──────────────────────────────────────────────────────────

std::pair<ElfScanner, ModuleInfo>* FMemoryAndroid::GetOrInsertModuleCache(const std::string& ModuleName) const
{
	if (ModuleCache.contains(ModuleName))
		return &ModuleCache[ModuleName];

	auto ModInfoFromElf = [](ElfScanner& Elf) -> ModuleInfo
	{
		std::vector<MemRegionInfo> Segments;
		for (const auto& Seg : Elf.segments())
		{
			MemRegionInfo S{Seg.pathname, Seg.startAddress, Seg.endAddress, Seg.offset, Seg.readable, Seg.writeable, Seg.executable};
			Segments.push_back(S);
		}

		ModuleInfo ModInfo{Elf.realPath(), Elf.base(), Elf.end(), Elf.base(), std::move(Segments)};
		return ModInfo;
	};

	{
		ElfScanner Elf = KittyMemMgr.elfScanner.createWithSoInfo(KittyMemMgr.linkerScanner.findSoInfo(ModuleName));
		if (Elf.isValid())
		{
			ModuleInfo ModInfo      = ModInfoFromElf(Elf);
			ModuleCache[ModuleName] = {Elf, ModInfo};
			return &ModuleCache[ModuleName];
		}
	}

	{
		ElfScanner Elf = KittyMemMgr.elfScanner.createWithSoInfo(KittyMemMgr.nbScanner.findSoInfo(ModuleName));
		if (Elf.isValid())
		{
			ModuleInfo ModInfo      = ModInfoFromElf(Elf);
			ModuleCache[ModuleName] = {Elf, ModInfo};
			return &ModuleCache[ModuleName];
		}
	}

	{
		ElfScanner Elf = KittyMemMgr.elfScanner.findElf(ModuleName);
		if (Elf.isValid())
		{
			ModuleInfo ModInfo      = ModInfoFromElf(Elf);
			ModuleCache[ModuleName] = {Elf, ModInfo};
			return &ModuleCache[ModuleName];
		}
	}

	return nullptr;
}

ModuleInfo FMemoryAndroid::GetModuleInfo(const std::string& ModuleName) const
{
	auto Module = GetOrInsertModuleCache(ModuleName);
	return Module ? Module->second : ModuleInfo{};
}

uintptr_t FMemoryAndroid::FindModuleSymbol(const std::string& ModuleName, const std::string& SymbolName) const
{
	if (ModuleName.empty() || SymbolName.empty())
		return 0;

	auto Module = GetOrInsertModuleCache(ModuleName);
	if (Module)
	{
		if (Module->first.isValid())
		{
			uintptr_t Ret = Module->first.findSymbol(SymbolName);
			if (Ret == 0)
				Ret = Module->first.findDebugSymbol(SymbolName);

			return Ret;
		}
	}

	return 0;
}

ModuleInfo FMemoryAndroid::GetUnrealModule() const
{
	if (CachedUnrealModule.first.isValid() && CachedUnrealModule.second.IsValid())
		return CachedUnrealModule.second;

	if (!MD7::Globals::GSettings.General.UnrealModuleName.empty())
	{
		auto Module = GetOrInsertModuleCache(MD7::Globals::GSettings.General.UnrealModuleName);
		if (Module)
		{
			CachedUnrealModule = *Module;
			return CachedUnrealModule.second;
		}
	}

	for (const std::string& Name : MD7::Globals::GSettings.General.AndroidUnrealDefaultNames)
	{
		auto Module = GetOrInsertModuleCache(Name);
		if (Module)
		{
			CachedUnrealModule = *Module;
			return CachedUnrealModule.second;
		}
	}

	return ModuleInfo{};
}

/*
 * Walks .rel(a).plt to find the slot a named import is called through.
 *
 * The slot is identified by address rather than by the pointer inside it: that pointer only
 * becomes meaningful once the loader has bound it, and it points wherever the provider happened
 * to land. The relocation table gives the address directly and is valid either way.
 */
uintptr_t FMemoryAndroid::FindUnrealImportSlot(const std::string& SymbolName) const
{
	if (SymbolName.empty())
		return 0;

	if (!CachedUnrealModule.first.isValid())
		((void)GetUnrealModule());

	const ElfScanner& Elf = CachedUnrealModule.first;
	if (!Elf.isValid())
		return 0;

	const uintptr_t LoadBias  = Elf.loadBias();
	const uintptr_t SymTab    = Elf.symbolTable();
	const uintptr_t StrTab    = Elf.stringTable();
	const size_t SymEntSize   = Elf.symbolEntrySize();
	if (!LoadBias || !SymTab || !StrTab || !SymEntSize)
		return 0;

	// Link-time addresses in the dynamic array are below the load bias; runtime ones are not.
	auto ToRuntime = [LoadBias](uintptr_t Address) -> uintptr_t
	{
		return Address && Address < LoadBias ? LoadBias + Address : Address;
	};

	uintptr_t JmpRel = 0;
	size_t PltRelSz  = 0;
	size_t PltRel    = 0;
	for (const KT_ElfW(Dyn)& Dyn : Elf.dynamics())
	{
		switch (Dyn.d_tag)
		{
		case DT_JMPREL:
			JmpRel = ToRuntime(static_cast<uintptr_t>(Dyn.d_un.d_ptr));
			break;
		case DT_PLTRELSZ:
			PltRelSz = static_cast<size_t>(Dyn.d_un.d_val);
			break;
		case DT_PLTREL:
			PltRel = static_cast<size_t>(Dyn.d_un.d_val);
			break;
		default:
			break;
		}
	}

	if (!JmpRel || !PltRelSz)
		return 0;

	// ARM64 uses RELA, ARM32 uses REL; the entry layouts differ in size but share the leading
	// r_offset/r_info pair, which is all that is needed here.
	const bool bIsRela      = PltRel == DT_RELA;
	const size_t EntrySize  = bIsRela ? sizeof(KT_ElfW(Rela)) : sizeof(KT_ElfW(Rel));
	const size_t EntryCount = PltRelSz / EntrySize;

	std::vector<char> NameBuffer(SymbolName.size() + 1);

	for (size_t i = 0; i < EntryCount; i++)
	{
		const uintptr_t EntryAddr = JmpRel + i * EntrySize;

		KT_ElfW(Rel) Entry{};
		if (ReadBytes(EntryAddr, &Entry, sizeof(Entry)) != sizeof(Entry))
			continue;

		KT_ElfW(Sym) Symbol{};
		const uintptr_t SymAddr =
#if defined(__LP64__)
		    SymTab + ELF64_R_SYM(Entry.r_info) * SymEntSize;
#else
		    SymTab + ELF32_R_SYM(Entry.r_info) * SymEntSize;
#endif
		if (ReadBytes(SymAddr, &Symbol, sizeof(Symbol)) != sizeof(Symbol) || Symbol.st_name == 0)
			continue;

		// Reads only as much as the candidate name needs, and requires the terminator so a
		// longer symbol sharing the same prefix does not match.
		if (ReadBytes(StrTab + Symbol.st_name, NameBuffer.data(), NameBuffer.size()) != NameBuffer.size())
			continue;

		if (NameBuffer.back() == '\0' && std::memcmp(NameBuffer.data(), SymbolName.data(), SymbolName.size()) == 0)
			return ToRuntime(static_cast<uintptr_t>(Entry.r_offset));
	}

	return 0;
}

uintptr_t FMemoryAndroid::FindUnrealSymbol(const std::string& SymbolName) const
{
	if (!CachedUnrealModule.first.isValid())
		((void)GetUnrealModule());

	if (CachedUnrealModule.first.isValid())
	{
		uintptr_t Ret = CachedUnrealModule.first.findSymbol(SymbolName);
		if (Ret == 0)
			Ret = CachedUnrealModule.first.findDebugSymbol(SymbolName);

		return Ret;
	}

	return 0;
}

bool FMemoryAndroid::DumpUnrealModule(const std::string& DestinationPath) const
{
	if (!CachedUnrealModule.first.isValid())
		((void)GetUnrealModule());

	if (!CachedUnrealModule.first.isValid())
		return false;

	return KittyMemMgr.dumpMemELF(CachedUnrealModule.first, DestinationPath);
}

uintptr_t FMemoryAndroid::FindPatternInRange(uintptr_t Start,
                                             size_t Range,
                                             const std::string& Pattern,
                                             int Step,
                                             uint32_t SkipCount) const
{
	uint32_t Skipped = 0;
	for (const auto& Segment : BuildSegmentsRanges(Start, Range))
	{
		uintptr_t SubStart = Segment.GetStart();
		uintptr_t SubEnd   = Segment.GetEnd();

		uintptr_t Cur = SubStart;
		while (Cur < SubEnd)
		{
			uintptr_t Result = KittyMemMgr.memScanner.findIdaPatternFirst(Cur, SubEnd, Pattern);
			if (!Result)
				break;
			if (Skipped++ >= SkipCount)
				return Result + Step;
			Cur = Result + 4; // ARM64 instruction width
		}
	}
	return 0;
}

std::vector<uintptr_t> FMemoryAndroid::FindAllPatternInRange(uintptr_t Start,
                                                             size_t Range,
                                                             const std::string& Pattern,
                                                             int Step,
                                                             size_t MaxHits) const
{
	std::vector<uintptr_t> Results;
	for (const auto& Segment : BuildSegmentsRanges(Start, Range))
	{
		uintptr_t SubStart = Segment.GetStart();
		uintptr_t SubEnd   = Segment.GetEnd();

		for (uintptr_t R : KittyMemMgr.memScanner.findIdaPatternAll(SubStart, SubEnd, Pattern))
		{
			Results.push_back(R + Step);
			if (MaxHits && Results.size() >= MaxHits)
				return Results;
		}
	}
	return Results;
}

uintptr_t FMemoryAndroid::FindAlignedValueInRange(uintptr_t Value,
                                                  int32_t Alignment,
                                                  uintptr_t Start,
                                                  size_t Range) const
{
	for (const auto& Segment : BuildSegmentsRanges(Start, Range))
	{
		uintptr_t SubStart = Segment.GetStart();
		uintptr_t SubEnd   = Segment.GetEnd();

		if (Alignment > 1)
			SubStart = (SubStart + Alignment - 1) & ~static_cast<uintptr_t>(Alignment - 1);
		if (SubStart >= SubEnd)
			continue;
		if (uintptr_t R = BulkFindFirst(Value, Alignment, SubStart, SubEnd))
			return R;
	}
	return 0;
}

std::vector<uintptr_t> FMemoryAndroid::FindAllAlignedValuesInRange(uintptr_t Value,
                                                                   int32_t Alignment,
                                                                   uintptr_t Start,
                                                                   size_t Range,
                                                                   size_t MaxHits) const
{
	std::vector<uintptr_t> Results;
	for (const auto& Segment : BuildSegmentsRanges(Start, Range))
	{
		uintptr_t SubStart = Segment.GetStart();
		uintptr_t SubEnd   = Segment.GetEnd();

		if (Alignment > 1)
			SubStart = (SubStart + Alignment - 1) & ~static_cast<uintptr_t>(Alignment - 1);
		if (SubStart >= SubEnd)
			continue;
		BulkFindAll(Value, Alignment, SubStart, SubEnd, Results, MaxHits);
		if (MaxHits && Results.size() >= MaxHits)
			return Results;
	}
	return Results;
}

std::unordered_map<uintptr_t, std::vector<uintptr_t>> FMemoryAndroid::FindAllAlignedValuesInRangeMulti(
    const std::vector<uintptr_t>& Values, int32_t Alignment, uintptr_t Start, size_t Range, size_t MaxHitsPerValue) const
{
	std::unordered_map<uintptr_t, std::vector<uintptr_t>> Results;
	for (const auto& Segment : BuildSegmentsRanges(Start, Range))
	{
		uintptr_t SubStart = Segment.GetStart();
		uintptr_t SubEnd   = Segment.GetEnd();

		if (Alignment > 1)
			SubStart = (SubStart + Alignment - 1) & ~static_cast<uintptr_t>(Alignment - 1);
		if (SubStart >= SubEnd)
			continue;
		BulkFindAllMulti(Values, Alignment, SubStart, SubEnd, Results, MaxHitsPerValue);
	}
	return Results;
}

uintptr_t FMemoryAndroid::FindRawDataInRange(const void* Data,
                                             size_t DataSize,
                                             uintptr_t Start,
                                             size_t Range) const
{
	for (const auto& Segment : BuildSegmentsRanges(Start, Range))
	{
		uintptr_t SubStart = Segment.GetStart();
		uintptr_t SubEnd   = Segment.GetEnd();

		if (SubEnd - SubStart < DataSize)
			continue;
		if (uintptr_t R = KittyMemMgr.memScanner.findDataFirst(SubStart, SubEnd, Data, DataSize))
			return R;
	}
	return 0;
}

std::vector<uintptr_t> FMemoryAndroid::FindAllRawDataInRange(const void* Data,
                                                             size_t DataSize,
                                                             uintptr_t Start,
                                                             size_t Range,
                                                             size_t MaxHits) const
{
	std::vector<uintptr_t> Results;
	for (const auto& Segment : BuildSegmentsRanges(Start, Range))
	{
		uintptr_t SubStart = Segment.GetStart();
		uintptr_t SubEnd   = Segment.GetEnd();

		if (SubEnd - SubStart < DataSize)
			continue;
		for (uintptr_t R : KittyMemMgr.memScanner.findDataAll(SubStart, SubEnd, Data, DataSize))
		{
			Results.push_back(R);
			if (MaxHits && Results.size() >= MaxHits)
				return Results;
		}
	}
	return Results;
}

#endif // __ANDROID__
