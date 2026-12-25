#include "CppGenerator.h"

#include <algorithm>
#include <array>
#include <bit>
#include <iostream>
#include <unordered_map>
#include <vector>

#include "../../Engine/OffsetFinder/Layouts.h"
#include "../../Engine/OffsetFinder/Offsets.h"
#include "../../Engine/Unreal/ObjectArray.h"
#include "../../Memory/IMemory.h"
#include "../../Settings.h"
#include "../../Utils/Logger.h"
#include "../../Utils/Utils.h"

#include "../SharedPredefinedMembers.h"

#include "../Managers/MemberManager.h"
#include "../Wrappers/MemberWrappers.h"

namespace CppGeneratorUtils
{
	inline std::string GetTypeFromSize(uint8 Size, bool bIsSigned = false)
	{
		switch (Size)
		{
		case 1:
			return bIsSigned ? "int8" : "uint8";
		case 2:
			return bIsSigned ? "int16" : "uint16";
		case 4:
			return bIsSigned ? "int32" : "uint32";
		case 8:
			return bIsSigned ? "int64" : "uint64";
		default:
			return "INVALID_TYPE_SIZE_FOR_BIT_PADDING";
		}
	}

	/// @brief A struct member with a decryption hook: private in the SDK and read only through its getter.
	struct FEngineFieldAccessor
	{
		const char* StructName;
		const char* MemberName;
		const char* GetterName;
		const std::string* GetterBody;
		const char* SetterName        = nullptr;
		const std::string* SetterBody = nullptr;
	};

	const std::vector<FEngineFieldAccessor>& GetEngineFieldAccessors()
	{
		static std::vector<FEngineFieldAccessor> Accessors;

		if (!Accessors.empty())
			return Accessors;

		const FSettings::CppGenerator::FEngineFieldAccessors& Bodies = MD7::Globals::GSettings.CppGenerator.EngineFieldAccessors;
		const char* PropertyStruct                             = InternalSettings::bUseFProperty ? "FProperty" : "UProperty";

		Accessors = {
		    {"FName", "ComparisonIndex", "GetComparisonIndex", &Bodies.FName.CompIdx},
		    {"FName", "Number", "GetNumber", &Bodies.FName.Number},

		    {"UObject", "Flags", "GetFlags", &Bodies.UObject.Flags},
		    {"UObject", "Index", "GetIndex", &Bodies.UObject.Index},
		    {"UObject", "Class", "GetClass", &Bodies.UObject.Class},
		    {"UObject", "Outer", "GetOuter", &Bodies.UObject.Outer},

		    {"FWeakObjectPtr", "ObjectIndex", "GetObjectIndex", &Bodies.WeakObjectPtr.ObjectIndex},
		    {"FWeakObjectPtr", "ObjectSerialNumber", "GetObjectSerialNumber", &Bodies.WeakObjectPtr.ObjectSerialNumber},

		    {"UStruct", "SuperStruct", "GetSuperStruct", &Bodies.UStruct.SuperStruct},
		    {"UStruct", "Children", "GetChildren", &Bodies.UStruct.Children},
		    {"UStruct", "ChildProperties", "GetChildProperties", &Bodies.UStruct.ChildProperties},
		    {"UStruct", "Size", "GetSize", &Bodies.UStruct.Size},
		    {"UStruct", "MinAlignment", "GetMinAlignment", &Bodies.UStruct.MinAlignment},

		    {"UClass", "CastFlags", "GetCastFlags", &Bodies.UClass.CastFlags},
		    {"UClass", "ClassDefaultObject", "GetClassDefaultObject", &Bodies.UClass.ClassDefaultObject},
		    {"UClass", "ImplementedInterfaces", "GetImplementedInterfaces", &Bodies.UClass.ImplementedInterfaces},

		    {"UFunction", "FunctionFlags", "GetFunctionFlags", &Bodies.UFunction.FunctionFlags, "SetFunctionFlags", &Bodies.UFunction.SetFunctionFlags},
		    {"UFunction", "NumParams", "GetNumParams", &Bodies.UFunction.NumParams},
		    {"UFunction", "ParamSize", "GetParamSize", &Bodies.UFunction.ParamSize},
		    {"UFunction", "ExecFunction", "GetExecFunction", &Bodies.UFunction.ExecFunction},

		    {PropertyStruct, "ArrayDim", "GetArrayDim", &Bodies.Property.ArrayDim},
		    {PropertyStruct, "ElementSize", "GetElementSize", &Bodies.Property.ElementSize},
		    {PropertyStruct, "PropertyFlags", "GetPropertyFlags", &Bodies.Property.PropertyFlags},
		    {PropertyStruct, "Offset", "GetOffset", &Bodies.Property.Offset_Internal},
		};

		if (MD7::Globals::GLayouts.NamesLayout->GetType() == ENamesType::Array)
		{
			Accessors.push_back({"TNameEntryArray", "NumElements", "GetNumElements", &Bodies.NameArray.NumElements});
			Accessors.push_back({"FNameEntry", "Index", "GetIndex", &Bodies.NameArray.FNameEntry.Index});
		}
		else
		{
			Accessors.push_back({"FNamePool", "MaxChunkIndex", "GetMaxChunkIndex", &Bodies.NamePool.MaxChunkIndex});
			Accessors.push_back({"FNamePool", "ByteCursor", "GetByteCursor", &Bodies.NamePool.ByteCursor});
			Accessors.push_back({"FNameEntry", "Header", "GetHeader", &Bodies.NamePool.FNameEntry.Header});
		}

		if (MD7::Globals::GLayouts.ObjectsLayout->GetType() == EObjectsType::Array)
		{
			Accessors.push_back({"TUObjectArray", "Objects", "GetObjects", &Bodies.FixedObjects.Objects});
			Accessors.push_back({"TUObjectArray", "NumElements", "GetNumElements", &Bodies.FixedObjects.NumObjects});
			Accessors.push_back({"TUObjectArray", "MaxElements", "GetMaxElements", &Bodies.FixedObjects.MaxObjects});
			Accessors.push_back({"FUObjectItem", "Object", "GetObject", &Bodies.FixedObjects.FUObjectItem.Object});
		}
		else
		{
			Accessors.push_back({"TUObjectArray", "Objects", "GetObjects", &Bodies.ChunkedObjects.Objects});
			Accessors.push_back({"TUObjectArray", "NumElements", "GetNumElements", &Bodies.ChunkedObjects.NumElements});
			Accessors.push_back({"TUObjectArray", "MaxElements", "GetMaxElements", &Bodies.ChunkedObjects.MaxElements});
			Accessors.push_back({"TUObjectArray", "MaxChunks", "GetMaxChunks", &Bodies.ChunkedObjects.MaxChunks});
			Accessors.push_back({"TUObjectArray", "NumChunks", "GetNumChunks", &Bodies.ChunkedObjects.NumChunks});
			Accessors.push_back({"FUObjectItem", "Object", "GetObject", &Bodies.ChunkedObjects.FUObjectItem.Object});
		}

		return Accessors;
	}

	const FEngineFieldAccessor* FindEngineFieldAccessor(const std::string& StructName, const std::string& MemberName)
	{
		for (const FEngineFieldAccessor& Accessor : GetEngineFieldAccessors())
		{
			if (StructName == Accessor.StructName && MemberName == Accessor.MemberName)
				return &Accessor;
		}

		return nullptr;
	}

	bool HasEngineFieldAccessors(const std::string& StructName, const MemberManager& Members)
	{
		for (const PropertyWrapper& Member : Members.IterateMembers())
		{
			if (!Member.IsStatic() && FindEngineFieldAccessor(StructName, Member.GetName()))
				return true;
		}

		return false;
	}

	/// @brief Indents a function body, braces included, by one tab for a definition inside a class.
	std::string IndentBody(const std::string& Body)
	{
		std::string Out = "\t";

		for (size_t i = 0; i < Body.size(); i++)
		{
			Out += Body[i];

			if (Body[i] == '\n' && i + 1 < Body.size() && Body[i + 1] != '\n')
				Out += '\t';
		}

		if (Out.back() != '\n')
			Out += '\n';

		return Out;
	}

	/// @brief The getter, and setter where the SDK writes the field, of every member of @p StructName with a hook.
	std::string GenerateEngineFieldAccessorFunctions(const std::string& StructName, const MemberManager& Members)
	{
		std::string Out;

		for (const PropertyWrapper& Member : Members.IterateMembers())
		{
			if (Member.IsStatic())
				continue;

			const FEngineFieldAccessor* Accessor = FindEngineFieldAccessor(StructName, Member.GetName());

			if (!Accessor)
				continue;

			const std::string& Name = Member.GetName();

			const std::string DefaultGetter = fmt::format("{{\n\treturn {};\n}}", Name);

			Out += fmt::format("\tinline decltype({0}) {1}() const\n{2}", Name, Accessor->GetterName, IndentBody(Accessor->GetterBody->empty() ? DefaultGetter : *Accessor->GetterBody));

			if (Accessor->SetterName)
			{
				const std::string DefaultSetter = fmt::format("{{\n\t{} = Value;\n}}", Name);
				Out += fmt::format("\tinline void {1}(decltype({0}) Value)\n{2}", Name, Accessor->SetterName, IndentBody(Accessor->SetterBody->empty() ? DefaultSetter : *Accessor->SetterBody));
			}
		}

		return Out;
	}
}

std::string CppGenerator::MakeMemberString(
    const std::string& Type,
    const std::string& Name,
    std::string&& Comment)
{
	const auto& Settings = MD7::Globals::GSettings.CppGenerator;

	if (Settings.UseMemberCustomSpacing)
	{
		const int TypeWidth = Settings.MemberTypeColumnWidth;
		const int NameWidth = Settings.MemberNameColumnWidth;

		int NumSpacesToComment;

		if (Type.length() < static_cast<size_t>(TypeWidth))
		{
			NumSpacesToComment = NameWidth;
		}
		else if ((Type.length() + Name.length()) > static_cast<size_t>(TypeWidth + NameWidth))
		{
			NumSpacesToComment = 1;
		}
		else
		{
			NumSpacesToComment = NameWidth - (Type.length() - TypeWidth);
		}

		return fmt::format("\t{:{}} {:{}} // {}\n",
		                   Type,
		                   TypeWidth,
		                   Name + ";",
		                   NumSpacesToComment,
		                   std::move(Comment));
	}

	return fmt::format("\t{} {}; // {}\n", Type, Name, std::move(Comment));
}


std::string CppGenerator::MakeEnumMemberString(const std::string& Name, const std::string& Value, const std::string& Underlyingtype, bool bIsOutOfRange)
{
	const auto& Settings = MD7::Globals::GSettings.CppGenerator;

	if (Settings.UseMemberCustomSpacing)
	{
		if (bIsOutOfRange)
		{
			return fmt::format("\t// {:{}} = {} // (out of range for {}),\n", Name, Settings.MemberNameColumnWidth, Value, Underlyingtype);
		}
		return fmt::format("\t{:{}} = {},\n", Name, Settings.MemberNameColumnWidth, Value);
	}

	if (bIsOutOfRange)
	{
		return fmt::format("\t// {} = {} // (out of range for {}),\n", Name, Value, Underlyingtype);
	}
	return fmt::format("\t{} = {},\n", Name, Value);
}

std::string CppGenerator::MakeMemberStringWithoutName(const std::string& Type)
{
	return '\t' + Type + ";\n";
}


std::string CppGenerator::GenerateBytePadding(const int32 Offset, const int32 PadSize, std::string&& Reason)
{
	return MakeMemberString("uint8", fmt::format("Pad_{:X}[0x{:X}]", Offset, PadSize), fmt::format("0x{:04X}(0x{:04X})({})", Offset, PadSize, std::move(Reason)));
}

std::string CppGenerator::GenerateBitPadding(uint8 UnderlayingSizeBytes, const uint8 PrevBitPropertyEndBit, const int32 Offset, const int32 PadSize, std::string&& Reason)
{
	return MakeMemberString(CppGeneratorUtils::GetTypeFromSize(UnderlayingSizeBytes), fmt::format("BitPad_{:X}_{:X} : {:d}", Offset, PrevBitPropertyEndBit, PadSize), fmt::format("0x{:04X}(0x{:04X})({})", Offset, UnderlayingSizeBytes, std::move(Reason)));
}

std::string CppGenerator::GenerateMembers(const StructWrapper& Struct, const MemberManager& Members, int32 SuperSize, int32 SuperLastMemberEnd, int32 SuperAlign, int32 PackageIndex)
{
	constexpr uint64 EstimatedCharactersPerLine = 0xF0;

	const bool bIsUnion = Struct.IsUnion();

	std::string OutMembers;
	OutMembers.reserve(Members.GetNumMembers() * EstimatedCharactersPerLine);

	bool bEncounteredZeroSizedVariable = false;
	bool bEncounteredStaticVariable    = false;
	bool bAddedSpaceZeroSized          = false;
	bool bAddedSpaceStatic             = false;

	auto AddSpaceBetweenSticAndNormalMembers = [&](const PropertyWrapper& Member)
	{
		if (!bAddedSpaceStatic && bEncounteredZeroSizedVariable && !Member.IsZeroSizedMember()) [[unlikely]]
		{
			OutMembers           += '\n';
			bAddedSpaceZeroSized  = true;
		}

		if (!bAddedSpaceStatic && bEncounteredStaticVariable && !Member.IsStatic()) [[unlikely]]
		{
			OutMembers        += '\n';
			bAddedSpaceStatic  = true;
		}

		bEncounteredZeroSizedVariable = Member.IsZeroSizedMember();
		bEncounteredStaticVariable    = Member.IsStatic() && !Member.IsZeroSizedMember();
	};

	bool bLastPropertyWasBitField = false;

	int32 PrevPropertyEnd       = SuperSize;
	int32 PrevBitPropertyEnd    = 0;
	int32 PrevBitPropertyEndBit = 1;

	uint8 PrevBitPropertySize           = 0x1;
	int32 PrevBitPropertyOffset         = 0x0;
	uint64 PrevNumBitsInUnderlayingType = 0x8;

	const std::string AccessorStructName = GetStructPrefixedName(Struct);
	bool bInPrivateSection               = false;

	// const int32 SuperTrailingPaddingSize = SuperSize - SuperLastMemberEnd;
	// bool bIsFirstSizedMember = true;

	for (const PropertyWrapper& Member : Members.IterateMembers())
	{
		AddSpaceBetweenSticAndNormalMembers(Member);

		const int32 MemberOffset = Member.GetOffset();
		const int32 MemberSize   = Member.GetSize();

		const int32 CurrentPropertyEnd = MemberOffset + MemberSize;

		std::string Comment = fmt::format("0x{:04X}(0x{:04X})({})", MemberOffset, MemberSize, Member.GetFlagsOrCustomComment());

		const bool bIsBitField = Member.IsBitField();

		/* Padding between two bitfields at different byte-offsets */
		if (CurrentPropertyEnd > PrevPropertyEnd && bLastPropertyWasBitField && bIsBitField && uint64(PrevBitPropertyEndBit) < PrevNumBitsInUnderlayingType && !bIsUnion)
		{
			OutMembers            += GenerateBitPadding(PrevBitPropertySize, PrevBitPropertyEndBit, PrevBitPropertyOffset, PrevNumBitsInUnderlayingType - PrevBitPropertyEndBit, "Fixing Bit-Field Size For New Byte [ Dumper-7 ]");
			PrevBitPropertyEndBit  = 0;
		}

		if (MemberOffset > PrevPropertyEnd && !bIsUnion)
			OutMembers += GenerateBytePadding(PrevPropertyEnd, MemberOffset - PrevPropertyEnd, "Fixing Size After Last Property [ Dumper-7 ]");

		// bIsFirstSizedMember = Member.IsZeroSizedMember() || Member.IsStatic();

		if (bIsBitField)
		{
			const uint8 BitFieldIndex = Member.GetBitIndex();
			const uint8 BitSize       = Member.GetBitCount();

			if (CurrentPropertyEnd > PrevPropertyEnd)
				PrevBitPropertyEndBit = 0x0;

			std::string BitfieldInfoComment = fmt::format("BitIndex: 0x{:02X}, PropSize: 0x{:04X} ({})", BitFieldIndex, MemberSize, Member.GetFlagsOrCustomComment());
			Comment                         = fmt::format("0x{:04X}(0x{:04X})({})", MemberOffset, MemberSize, BitfieldInfoComment);

			if (PrevBitPropertyEnd < MemberOffset)
				PrevBitPropertyEndBit = 0;

			if (PrevBitPropertyEndBit < BitFieldIndex && !bIsUnion)
				OutMembers += GenerateBitPadding(MemberSize, PrevBitPropertyEndBit, MemberOffset, BitFieldIndex - PrevBitPropertyEndBit, "Fixing Bit-Field Size Between Bits [ Dumper-7 ]");

			PrevBitPropertyEndBit = BitFieldIndex + BitSize;
			PrevBitPropertyEnd    = MemberOffset + MemberSize;

			PrevBitPropertySize   = MemberSize;
			PrevBitPropertyOffset = MemberOffset;

			PrevNumBitsInUnderlayingType = (MemberSize * 0x8ull);
		}

		bLastPropertyWasBitField = bIsBitField;

		if (!Member.IsStatic()) [[likely]]
			PrevPropertyEnd = MemberOffset + (MemberSize * Member.GetArrayDim());

		std::string MemberName = Member.GetName();

		if (Member.GetArrayDim() > 1)
		{
			MemberName += fmt::format("[0x{:X}]", Member.GetArrayDim());
		}
		else if (bIsBitField)
		{
			MemberName += (" : " + std::to_string(Member.GetBitCount()));
		}

		if (Member.HasDefaultValue()) [[unlikely]]
			MemberName += (" = " + Member.GetDefaultValue());

		const bool bAllowForConstPtrMembers = Struct.IsFunction();

		// Hooked fields may hold encoded values, so only their getters are public.
		const bool bIsAccessorMember = !Member.IsStatic() && !Member.IsZeroSizedMember() && CppGeneratorUtils::FindEngineFieldAccessor(AccessorStructName, Member.GetName());

		if (bIsAccessorMember != bInPrivateSection)
		{
			OutMembers        += bIsAccessorMember ? "\nprivate:\n" : "\npublic:\n";
			bInPrivateSection  = bIsAccessorMember;
		}

		/* using directives */
		if (Member.IsZeroSizedMember()) [[unlikely]]
		{
			OutMembers += MakeMemberStringWithoutName(GetMemberTypeString(Member, PackageIndex, bAllowForConstPtrMembers));
		}
		else [[likely]]
		{
			OutMembers += MakeMemberString(GetMemberTypeString(Member, PackageIndex, bAllowForConstPtrMembers), MemberName, std::move(Comment));
		}
	}

	/*
	 * A struct with bHasReusedTrailingPadding is expected to let a derived class place its own
	 * first member inside its trailing bytes (the same layout a real empty base class gets via the
	 * compiler's empty-base-optimization/tail-padding reuse). Materializing an explicit pad member
	 * here would occupy that space with real data, preventing that reuse and shifting a derived
	 * class's members to the wrong offset.
	 *
	 * That reuse is only reliable when PrevPropertyEnd == 0, ie. every ancestor up to this point
	 * (this struct included) is genuinely empty with nothing real anywhere in the chain -- the
	 * classic empty-base-optimization case, where the compiler contributes zero bytes regardless of
	 * alignment. The moment some ancestor further up actually has real members (PrevPropertyEnd != 0),
	 * this struct being empty does NOT let a descendant's members start any earlier than that real
	 * ancestor's own end: plain, non-polymorphic types get no further tail-padding reuse beyond that
	 * point, so a gap here has to be filled explicitly or a descendant's members land one-or-more
	 * bytes earlier than the engine reports (confirmed empirically -- a real build placed a member
	 * exactly at the non-empty ancestor's unaligned end, not at this struct's own, larger, guessed
	 * "unaligned size"). Likewise, if the gap itself exceeds this struct's own alignment, bare
	 * alignment alone can never reach Struct.GetUnalignedSize() regardless of what feeds PrevPropertyEnd.
	 */
	if (!Struct.HasReusedTrailingPadding() || Struct.GetUnalignedSize() > Struct.GetAlignment() || PrevPropertyEnd != 0)
	{
		const int32 MissingByteCount = Struct.GetUnalignedSize() - PrevPropertyEnd;

		if (MissingByteCount > 0x0 /* >=Struct.GetAlignment()*/)
			OutMembers += GenerateBytePadding(PrevPropertyEnd, MissingByteCount, "Fixing Struct Size After Last Property [ Dumper-7 ]");
	}

	return OutMembers;
}

CppGenerator::FunctionInfo CppGenerator::GenerateFunctionInfo(const FunctionWrapper& Func, const bool bAddExplicitThis)
{
	FunctionInfo RetFuncInfo;

	if (Func.IsPredefined())
	{
		RetFuncInfo.RetType            = Func.GetPredefFuncReturnType();
		RetFuncInfo.FuncNameWithParams = Func.GetPredefFuncNameWithParams();

		return RetFuncInfo;
	}

	MemberManager FuncParams = Func.GetMembers();

	RetFuncInfo.FuncFlags          = Func.GetFunctionFlags();
	RetFuncInfo.bIsReturningVoid   = true;
	RetFuncInfo.RetType            = "void";
	RetFuncInfo.FuncNameWithParams = Func.GetName() + "(";

	bool bIsFirstParam = true;

	RetFuncInfo.UnrealFuncParams.reserve(5);

	if (bAddExplicitThis)
	{
		ParamInfo ThisParamInfo;

		ThisParamInfo.bIsConst  = Func.IsConst();
		ThisParamInfo.PropFlags = EPropertyFlags::Parm | EPropertyFlags::ReferenceParm;

		if (ThisParamInfo.bIsConst)
			ThisParamInfo.PropFlags |= EPropertyFlags::ConstParm;

		ThisParamInfo.bIsOutPtr    = false;
		ThisParamInfo.bIsOutRef    = false;
		ThisParamInfo.bIsMoveParam = false;
		ThisParamInfo.bIsRetParam  = false;
		ThisParamInfo.Type         = "const " + GetStructPrefixedName(Func.AsStruct()) + "*";
		ThisParamInfo.Name         = "This";
		RetFuncInfo.UnrealFuncParams.push_back(ThisParamInfo);
		RetFuncInfo.FuncNameWithParams += ThisParamInfo.Type + " " + ThisParamInfo.Name;

		bIsFirstParam = false;
	}

	for (const PropertyWrapper& Param : FuncParams.IterateMembers())
	{
		if (!Param.HasPropertyFlags(EPropertyFlags::Parm))
			continue;

		std::string Type = GetMemberTypeString(Param);

		const bool bIsConst = Param.HasPropertyFlags(EPropertyFlags::ConstParm);

		ParamInfo PInfo;

		const bool bIsRef = Param.HasPropertyFlags(EPropertyFlags::ReferenceParm);
		const bool bIsOut = bIsRef || Param.HasPropertyFlags(EPropertyFlags::OutParm);
		const bool bIsRet = Param.IsReturnParam();

		if (bIsConst && (!bIsOut || bIsRef || bIsRet))
			Type = "const " + Type;

		if (Param.IsReturnParam())
		{
			RetFuncInfo.RetType          = Type;
			RetFuncInfo.bIsReturningVoid = false;

			PInfo.PropFlags   = Param.GetPropertyFlags();
			PInfo.bIsConst    = false;
			PInfo.Name        = Param.GetName();
			PInfo.Type        = Type;
			PInfo.bIsRetParam = true;
			RetFuncInfo.UnrealFuncParams.push_back(PInfo);
			continue;
		}

		const bool bIsMoveType = Param.IsType(EClassCastFlags::StructProperty | EClassCastFlags::ArrayProperty | EClassCastFlags::StrProperty | EClassCastFlags::TextProperty | EClassCastFlags::MapProperty | EClassCastFlags::SetProperty);

		if (bIsOut)
			Type += bIsRef ? '&' : '*';

		if (!bIsOut && !bIsRef && bIsMoveType)
		{
			Type += "&";

			if (!bIsConst)
				Type = "const " + Type;
		}

		std::string ParamName = Param.GetName();

		PInfo.bIsOutPtr    = bIsOut && !bIsRef;
		PInfo.bIsOutRef    = bIsOut && bIsRef;
		PInfo.bIsMoveParam = bIsMoveType;
		PInfo.bIsRetParam  = false;
		PInfo.bIsConst     = bIsConst;
		PInfo.PropFlags    = Param.GetPropertyFlags();
		PInfo.Name         = ParamName;
		PInfo.Type         = Type;
		RetFuncInfo.UnrealFuncParams.push_back(PInfo);

		if (!bIsFirstParam)
			RetFuncInfo.FuncNameWithParams += ", ";

		RetFuncInfo.FuncNameWithParams += Type + " " + ParamName;

		bIsFirstParam = false;
	}

	RetFuncInfo.FuncNameWithParams += ")";

	return RetFuncInfo;
}

std::string CppGenerator::GenerateSingleFunction(const FunctionWrapper& Func, const std::string& StructName, StreamType& FunctionFile, StreamType& ParamFile, StreamType& AssertionFile)
{
	const auto& CppSettings = MD7::Globals::GSettings.CppGenerator;

	std::string InHeaderFunctionText;

	FunctionInfo FuncInfo = GenerateFunctionInfo(Func);

	const bool bHasInlineBody      = Func.HasInlineBody();
	const std::string TemplateText = (bHasInlineBody && Func.HasCustomTemplateText() ? (Func.GetPredefFunctionCustomTemplateText() + "\n\t") : "");

	const bool bIsConstFunc = Func.IsConst() && !Func.IsStatic();

	// Function declaration and inline-body generation
	{
		if (!Func.IsPredefined())
		{
			const auto UnrealFunc = Func.GetUnrealFunction();
			uintptr_t FuncOffset  = MD7::Globals::GMemory->GetUnrealModule().AddressToOffset(reinterpret_cast<uintptr_t>(UnrealFunc.GetExecFunction()));

			if (Func.HasFunctionFlag(EFunctionFlags::Native) & 1)
			{
				InHeaderFunctionText += fmt::format("\n\t// {}\n\t// [{}]\n\t// NumParams({}) | ParamSize(0x{:X}) | NativeExecOffset(0x{:X})\n", UnrealFunc.GetFullName(), UnrealFunc.StringifyFlags(), UnrealFunc.GetNumParams(), UnrealFunc.GetParamSize(), FuncOffset);
			}
			else if (Func.HasFunctionFlag(EFunctionFlags::BlueprintEvent) & 1)
			{
				InHeaderFunctionText += fmt::format("\n\t// {}\n\t// [{}]\n\t// NumParams({}) | ParamSize(0x{:X}) | UObject::ProcessInternal(0x{:X})\n", UnrealFunc.GetFullName(), UnrealFunc.StringifyFlags(), UnrealFunc.GetNumParams(), UnrealFunc.GetParamSize(), FuncOffset);
			}
			else if (Func.HasFunctionFlag(EFunctionFlags::UbergraphFunction) & 1)
			{
				InHeaderFunctionText += fmt::format("\n\t// {}\n\t// [{}]\n\t// NumParams({}) | ParamSize(0x{:X}) | UObject::ProcessInternal(0x{:X})\n", UnrealFunc.GetFullName(), UnrealFunc.StringifyFlags(), UnrealFunc.GetNumParams(), UnrealFunc.GetParamSize(), FuncOffset);
			}
		}

		InHeaderFunctionText += fmt::format("\t{}{}{}{}{}{}", TemplateText, (Func.IsStatic() ? "static " : ""), FuncInfo.RetType, (FuncInfo.RetType.empty() ? "" : " "), FuncInfo.FuncNameWithParams, bIsConstFunc ? " const" : "");
		InHeaderFunctionText += (bHasInlineBody ? ("\n\t" + Func.GetPredefFunctionInlineBody()) : ";") + "\n";
	}

	if (bHasInlineBody)
		return InHeaderFunctionText;

	if (Func.IsPredefined())
	{
		std::string CustomComment = Func.GetPredefFunctionCustomComment();

		FunctionFile << fmt::format(R"(
// Predefined Function
{}
{}{}{}::{}{}
{}

)",
		                            !CustomComment.empty() ? ("// " + CustomComment + '\n') : "",
		                            Func.GetPredefFuncReturnType(),
		                            Func.GetPredefFuncReturnType().empty() ? "" : " ",
		                            StructName,
		                            Func.GetPredefFuncNameWithParamsForCppFile(),
		                            bIsConstFunc ? " const" : "",
		                            Func.GetPredefFunctionBody());

		return InHeaderFunctionText;
	}

	std::string ParamStructName = GetStructPrefixedName(Func.AsStruct());

	// Parameter struct generation for unreal-functions
	if (!Func.IsPredefined() && Func.GetParamStructSize() > 0x0)
		GenerateStruct(Func.AsStruct(), ParamFile, FunctionFile, ParamFile, AssertionFile, -1, ParamStructName);


	std::string ParamVarCreationString = fmt::format(R"(
	{}{} Parms{{}};
)",
	                                                 !CppSettings.ParamNamespaceName.empty() ? fmt::format("{}::", CppSettings.ParamNamespaceName) : "",
	                                                 ParamStructName);

	constexpr const char* StoreFunctionFlagsString = R"(
	auto Flgs = Func->GetFunctionFlags();
	Func->SetFunctionFlags(Flgs | EFunctionFlags::Native);
)";

	std::string ParamDescriptionCommentString = "// Parameters:\n";
	std::string ParamAssignments;
	std::string OutPtrAssignments;
	std::string OutRefAssignments;
	std::string RetParamName = "ReturnValue";

	const bool bHasParams       = !FuncInfo.UnrealFuncParams.empty();
	bool bHasParamsToInit       = false;
	bool bHasOutPtrParamsToInit = false;
	bool bHasOutRefParamsToInit = false;

	const auto& Settings = MD7::Globals::GSettings.CppGenerator;

	for (const ParamInfo& PInfo : FuncInfo.UnrealFuncParams)
	{
		if (Settings.UseMemberCustomSpacing)
			ParamDescriptionCommentString += fmt::format("// {:{}} {:{}} ({})\n", PInfo.Type, Settings.MemberTypeColumnWidth, PInfo.Name, Settings.MemberNameColumnWidth, StringifyPropertyFlags(PInfo.PropFlags));
		else
			ParamDescriptionCommentString += fmt::format("// {} {} ({})\n", PInfo.Type, PInfo.Name, StringifyPropertyFlags(PInfo.PropFlags));

		if (PInfo.bIsRetParam)
		{
			RetParamName = PInfo.Name;
			continue;
		}

		if (PInfo.bIsOutPtr)
		{
			OutPtrAssignments      += !PInfo.bIsMoveParam ? fmt::format(R"(

	if ({0} != nullptr)
		*{0} = Parms.{0};)",
                                                                   PInfo.Name)
			                                              : fmt::format(R"(

	if ({0} != nullptr)
		*{0} = std::move(Parms.{0});)",
                                                                   PInfo.Name);
			bHasOutPtrParamsToInit  = true;
		}
		else
		{
			/*if (PInfo.Type.ends_with('*'))
			{
				ParamAssignments += fmt::format("\t*reinterpret_cast<{0}void**>(&Parms.{1}) = reinterpret_cast<{0}void*>({1});\n", PInfo.Type.starts_with("const ") ? "const " : "", PInfo.Name);
			}
			else
			{
				ParamAssignments += PInfo.bIsMoveParam ? fmt::format("\tParms.{0} = std::move({0});\n", PInfo.Name) : fmt::format("\tParms.{0} = {0};\n", PInfo.Name);
			}*/

			ParamAssignments += PInfo.bIsMoveParam ? fmt::format("\tParms.{0} = std::move({0});\n", PInfo.Name) : fmt::format("\tParms.{0} = {0};\n", PInfo.Name);

			bHasParamsToInit = true;
		}

		if (PInfo.bIsOutRef && !PInfo.bIsConst)
		{
			OutRefAssignments      += PInfo.bIsMoveParam ? fmt::format("\n\t{0} = std::move(Parms.{0});", PInfo.Name) : fmt::format("\n\t{0} = Parms.{0};", PInfo.Name);
			bHasOutRefParamsToInit  = true;
		}
	}

	ParamAssignments  = '\n' + ParamAssignments;
	OutRefAssignments = '\n' + OutRefAssignments;

	constexpr const char* RestoreFunctionFlagsString = R"(

	Func->SetFunctionFlags(Flgs);)";

	std::string ReturnValueString = fmt::format(R"(

	return Parms.{};)",
	                                            RetParamName);

	UEFunction UnrealFunc = Func.GetUnrealFunction();

	const bool bIsNativeFunc = Func.HasFunctionFlag(EFunctionFlags::Native);

	static auto PrefixQuotsWithBackslash = [](std::string&& Str) -> std::string
	{
		for (int i = 0; i < int(Str.size()); i++)
		{
			if (Str[i] == '"')
			{
				Str.insert(i, "\\");
				i++;
			}
		}

		return Str;
	};

	std::string FixedOuterName    = PrefixQuotsWithBackslash(UnrealFunc.GetOuter().GetName());
	std::string FixedFunctionName = PrefixQuotsWithBackslash(UnrealFunc.GetName());

	// Function implementation generation
	std::string FunctionImplementation = fmt::format(R"(
// {}
// ({})
{}
{} {}::{}{}
{{
	static class UFunction* Func = nullptr;

	if (Func == nullptr)
		Func = {}->GetFunction({}, {});
{}{}{}
	{}ProcessEvent(Func, {});{}{}{}{}
}}

)",
	                                                 UnrealFunc.GetFullName(),
	                                                 StringifyFunctionFlags(FuncInfo.FuncFlags),
	                                                 bHasParams ? ParamDescriptionCommentString : "",
	                                                 FuncInfo.RetType,
	                                                 StructName,
	                                                 FuncInfo.FuncNameWithParams,
	                                                 bIsConstFunc ? " const" : "",
	                                                 Func.IsStatic() ? "StaticClass()" : Func.IsInInterface() ? "AsUObject()->GetClass()"
	                                                                                                          : "UObject::GetClass()",
	                                                 !CppSettings.XORString.empty() ? fmt::format("{}(\"{}\")", CppSettings.XORString, FixedOuterName) : fmt::format("\"{}\"", FixedOuterName),
	                                                 !CppSettings.XORString.empty() ? fmt::format("{}(\"{}\")", CppSettings.XORString, FixedFunctionName) : fmt::format("\"{}\"", FixedFunctionName),
	                                                 bHasParams ? ParamVarCreationString : "",
	                                                 bHasParamsToInit ? ParamAssignments : "",
	                                                 bIsNativeFunc ? StoreFunctionFlagsString : "",
	                                                 Func.IsStatic() ? "GetDefaultObj()->" : Func.IsInInterface() ? "AsUObject()->"
	                                                                                                              : "UObject::",
	                                                 bHasParams ? "&Parms" : "nullptr",
	                                                 bIsNativeFunc ? RestoreFunctionFlagsString : "",
	                                                 bHasOutRefParamsToInit ? OutRefAssignments : "",
	                                                 bHasOutPtrParamsToInit ? OutPtrAssignments : "",
	                                                 !FuncInfo.bIsReturningVoid ? ReturnValueString : "");

	FunctionFile << FunctionImplementation;

	return InHeaderFunctionText;
}

std::string CppGenerator::GenerateFunctions(const StructWrapper& Struct, const MemberManager& Members, const std::string& StructName, StreamType& FunctionFile, StreamType& ParamFile, StreamType& AssertionFile)
{
	const auto& CppSettings = MD7::Globals::GSettings.CppGenerator;

	static PredefinedFunction StaticClass;
	static PredefinedFunction StaticName;
	static PredefinedFunction GetDefaultObj;

	static PredefinedFunction Interface_AsObject;
	static PredefinedFunction Interface_AsObject_Const;

	if (StaticClass.NameWithParams.empty())
		StaticClass = {
		    .CustomComment  = "Used with 'IsA' to check if an object is of a certain type",
		    .ReturnType     = "class UClass*",
		    .NameWithParams = "StaticClass()",

		    .bIsStatic     = true,
		    .bIsConst      = false,
		    .bIsBodyInline = true,
		    .bIsCtor       = false,
		};
	if (StaticName.NameWithParams.empty())
		StaticName = {
		    .CustomComment  = "Used with 'IsA' to check if an object is of a certain Blueprint class type",
		    .ReturnType     = "const class FName&",
		    .NameWithParams = "StaticName()",

		    .bIsStatic     = true,
		    .bIsConst      = false,
		    .bIsBodyInline = true,
		    .bIsCtor       = false,
		};


	if (GetDefaultObj.NameWithParams.empty())
		GetDefaultObj = {
		    .CustomComment  = "Only use the default object to call \"static\" functions",
		    .NameWithParams = "GetDefaultObj()",

		    .bIsStatic     = true,
		    .bIsConst      = false,
		    .bIsBodyInline = true,
		    .bIsCtor       = false,
		};
	if (Interface_AsObject.NameWithParams.empty())
	{
		Interface_AsObject = {
		    .CustomComment  = "UObject inheritance was removed from interfaces to avoid virtual inheritance in the SDK.",
		    .ReturnType     = "class UObject*",
		    .NameWithParams = "AsUObject()",

		    .bIsStatic     = false,
		    .bIsConst      = false,
		    .bIsBodyInline = true,
		    .bIsCtor       = false,
		};

		Interface_AsObject.Body = "{\n\treturn reinterpret_cast<UObject*>(this);\n}";
	}

	if (Interface_AsObject_Const.NameWithParams.empty())
	{
		Interface_AsObject_Const = {
		    .CustomComment  = "UObject inheritance was removed from interfaces to avoid virtual inheritance in the SDK.",
		    .ReturnType     = "const class UObject*",
		    .NameWithParams = "AsUObject()",

		    .bIsStatic     = false,
		    .bIsConst      = true,
		    .bIsBodyInline = true,
		    .bIsCtor       = false,
		};

		Interface_AsObject_Const.Body = "{\n\treturn reinterpret_cast<const UObject*>(this);\n}";
	}

	std::string InHeaderFunctionText;

	bool bIsFirstIteration  = true;
	bool bDidSwitch         = false;
	bool bWasLastFuncStatic = false;
	bool bWasLastFuncInline = false;
	bool bWaslastFuncConst  = false;

	const bool bIsInterface = Struct.IsInterface();

	for (const FunctionWrapper& Func : Members.IterateFunctions())
	{
		/* The function is no callable function, but instead just the signature of a TDelegate or TMulticastInlineDelegate */
		if (Func.GetFunctionFlags() & EFunctionFlags::Delegate)
			continue;

		// Handeling spacing between static and non-static, const and non-const, as well as inline and non-inline functions
		if (bWasLastFuncInline != Func.HasInlineBody() && !bIsFirstIteration)
		{
			InHeaderFunctionText += "\npublic:\n";
			bDidSwitch            = true;
		}

		if ((bWasLastFuncStatic != Func.IsStatic() || bWaslastFuncConst != Func.IsConst()) && !bIsFirstIteration && !bDidSwitch)
			InHeaderFunctionText += '\n';

		bWasLastFuncStatic = Func.IsStatic();
		bWasLastFuncInline = Func.HasInlineBody();
		bWaslastFuncConst  = Func.IsConst();
		bIsFirstIteration  = false;
		bDidSwitch         = false;

		InHeaderFunctionText += GenerateSingleFunction(Func, StructName, FunctionFile, ParamFile, AssertionFile);
	}

	/* Skip predefined classes, all structs and classes which don't inherit from UObject (very rare). */
	if (!Struct.IsUnrealStruct() || !Struct.IsClass() || !(Struct.GetSuper().IsValid() || Struct.IsExactClassUObject()))
		return InHeaderFunctionText;

	/* Special spacing for UClass specific functions 'StaticClass' and 'GetDefaultObj' */
	if (bWasLastFuncInline != StaticClass.bIsBodyInline && !bIsFirstIteration)
	{
		InHeaderFunctionText += "\npublic:\n";
		bDidSwitch            = true;
	}

	if ((bWasLastFuncStatic != StaticClass.bIsStatic || bWaslastFuncConst != StaticClass.bIsConst) && !bIsFirstIteration && !bDidSwitch)
		InHeaderFunctionText += '\n';

	static UEClass BPGeneratedClass = nullptr;

	if (BPGeneratedClass == nullptr)
		BPGeneratedClass = ObjectArray::FindClassFast("BlueprintGeneratedClass");

	const bool bIsBPStaticClass = Struct.IsAClassWithType(BPGeneratedClass);

	const bool bIsNameUnique = Struct.GetUniqueName().second;

	std::string Name     = bIsNameUnique ? Struct.GetRawName() : Struct.GetFullName();
	std::string NameText = !CppSettings.XORString.empty() ? fmt::format("{}(\"{}\")", CppSettings.XORString, Name) : fmt::format("\"{}\"", Name);

	if (bIsBPStaticClass)
	{
		StaticClass.Body = fmt::format(
		    R"({{
	BP_STATIC_CLASS_IMPL{}({})
}})",
		    (bIsNameUnique ? "" : "_FULLNAME"),
		    NameText);
	}
	else
	{
		StaticClass.Body = fmt::format(
		    R"({{
	STATIC_CLASS_IMPL{}({})
}})",
		    (bIsNameUnique ? "" : "_FULLNAME"),
		    NameText);
	}

	/* ClassName always uses the short name; prefix matches TCHAR (u"" for char16_t, L"" for wchar_t) */
	const std::string_view litPrefix = InternalSettings::bUseChar16String ? "u" : "L";
	NameText                         = !CppSettings.XORString.empty()
	                                       ? fmt::format("{}({}\"{}\")", CppSettings.XORString, litPrefix, Struct.GetRawName())
	                                       : fmt::format("{}\"{}\"", litPrefix, Struct.GetRawName());

	StaticName.Body = fmt::format(
	    R"({{
	STATIC_NAME_IMPL({})
}})",
	    NameText);

	/* Set class-specific parts of 'GetDefaultObj' */
	GetDefaultObj.ReturnType = fmt::format("class {}*", StructName);
	GetDefaultObj.Body       = fmt::format(
        R"({{
	return GetDefaultObjImpl<{}>();
}})",
        StructName);

	std::shared_ptr<StructWrapper> CurrentStructPtr  = std::make_shared<StructWrapper>(Struct);
	InHeaderFunctionText                            += GenerateSingleFunction(FunctionWrapper(CurrentStructPtr, &StaticClass), StructName, FunctionFile, ParamFile, AssertionFile);
	InHeaderFunctionText                            += GenerateSingleFunction(FunctionWrapper(CurrentStructPtr, &StaticName), StructName, FunctionFile, ParamFile, AssertionFile);
	InHeaderFunctionText                            += GenerateSingleFunction(FunctionWrapper(CurrentStructPtr, &GetDefaultObj), StructName, FunctionFile, ParamFile, AssertionFile);

	if (bIsInterface)
	{
		InHeaderFunctionText += '\n';

		InHeaderFunctionText += GenerateSingleFunction(FunctionWrapper(CurrentStructPtr, &Interface_AsObject), StructName, FunctionFile, ParamFile, AssertionFile);
		InHeaderFunctionText += GenerateSingleFunction(FunctionWrapper(CurrentStructPtr, &Interface_AsObject_Const), StructName, FunctionFile, ParamFile, AssertionFile);
	}

	return InHeaderFunctionText;
}

void CppGenerator::GenerateStruct(const StructWrapper& Struct, StreamType& StructFile, StreamType& FunctionFile, StreamType& ParamFile, StreamType& AssertionFile, int32 PackageIndex, const std::string& StructNameOverride)
{
	if (!Struct.IsValid())
		return;

	const std::string UniqueName = StructNameOverride.empty() ? GetStructPrefixedName(Struct) : StructNameOverride;
	std::string UniqueSuperName;

	const int32 StructAlignedSize           = Struct.GetSize();
	int32 SuperAlignedSize                  = 0x0;
	int32 SuperUnalignedSize                = 0x0;
	int32 SuperAlignment                    = 0x0;
	int32 SuperLastMemberEnd                = 0x0;
	bool bIsReusingTrailingPaddingFromSuper = false;

	StructWrapper Super = Struct.GetSuper();

	const bool bHasValidSuper = Super.IsValid() && !Struct.IsFunction() && !Struct.IsInterface();

	/* Ignore UFunctions with a valid Super field, parameter structs are not supposed inherit from eachother. */
	if (bHasValidSuper)
	{
		UniqueSuperName    = GetStructPrefixedName(Super);
		SuperAlignedSize   = Super.GetSize();
		SuperUnalignedSize = Super.GetUnalignedSize();
		SuperAlignment     = Super.GetAlignment();
		SuperLastMemberEnd = Super.GetLastMemberEnd();

		bIsReusingTrailingPaddingFromSuper = Super.HasReusedTrailingPadding();

		if (Super.IsCyclicWithPackage(PackageIndex)) [[unlikely]]
			UniqueSuperName = GetCycleFixupType(Super, true);
	}

	const bool bHasReusedTrailingPadding = Struct.HasReusedTrailingPadding();

	/*
	 * Where this struct's own members begin in the compiled object: the super's *data* size, never
	 * its aligned sizeof.
	 *
	 * Every generated type carries a user-provided constructor ('X() {}'), which makes it non-POD for
	 * layout, and the Itanium ABI then always allocates a derived class's members starting at the
	 * base's dsize. Tail padding is reused unconditionally -- not only when UE's reflection data
	 * happens to show a member sitting in it. Gating this on HasReusedTrailingPadding(), which is set
	 * only where such a member was actually observed, made every struct whose super ends unaligned
	 * declare itself one padding-gap too large, and the generated size assertion could then never
	 * hold. Verified on clang and gcc alike: with the constructor the first derived member lands at
	 * the base's dsize, without it at the base's aligned size.
	 *
	 * This costs nothing when the super has no tail padding (both sizes agree), and GenerateMembers
	 * only pads when a member's offset is strictly past PrevPropertyEnd, so it also stays correct when
	 * UE already places the first member inside that padding.
	 *
	 * Must match the offset GenerateMembers() is actually invoked with below, so that this struct's
	 * own comment/bHasMembers reasoning agrees with the PrevPropertyEnd it starts from.
	 */
	const int32 EffectiveSuperSize     = SuperUnalignedSize;
	const int32 StructSizeWithoutSuper = StructAlignedSize - EffectiveSuperSize;

	const bool bIsClass = Struct.IsClass();
	const bool bIsUnion = Struct.IsUnion();

	const bool bIsTemplatedType = Struct.HasCustomTemplateText();

	std::string AlignmentString = "";

	if (Struct.ShouldUseExplicitAlignment())
		AlignmentString = fmt::format("alignas(0x{:02X}) ", Struct.GetAlignment());
	else if (bHasReusedTrailingPadding)
		AlignmentString = fmt::format("SDK_ALIGN(0x{:02X}) ", Struct.GetAlignment());

	// Natively packed types get the engine's lower alignment; member offsets are already exact through explicit padding.
	const bool bIsPacked             = Struct.IsPacked();
	const std::string PackPushString = bIsPacked ? fmt::format("#pragma pack(push, 0x{:X})\n", Struct.GetAlignment()) : "";

	StructFile << fmt::format(R"(
// {}
// SuperAlignedSize(0x{:04X}) SuperUnalignedSize(0x{:04X}) SuperAlignment(0x{:04X}) SuperLastMemberEnd(0x{:04X})
// bHasReusedTrailingPadding({}) bIsReusingTrailingPaddingFromSuper({})
// StructAlignedSize(0x{:04X}) StructUnalignedSize(0x{:04X}) StructAlignment(0x{:04X})
// 0x{:04X} (0x{:04X} - 0x{:04X})
{}{}{} {}{}{}{}
{{
)",
	                          Struct.GetFullName(),
	                          SuperAlignedSize,
	                          SuperUnalignedSize,
	                          SuperAlignment,
	                          SuperLastMemberEnd,
	                          bHasReusedTrailingPadding,
	                          bIsReusingTrailingPaddingFromSuper,
	                          StructAlignedSize,
	                          Struct.GetUnalignedSize(),
	                          Struct.GetAlignment(),
	                          StructSizeWithoutSuper,
	                          StructAlignedSize,
	                          EffectiveSuperSize,
	                          PackPushString,
	                          bIsTemplatedType ? (Struct.GetCustomTemplateText() + "\n") : "",
	                          bIsClass ? "class" : (bIsUnion ? "union" : "struct"),
	                          AlignmentString,
	                          UniqueName,
	                          MD7::Globals::GSettings.CppGenerator.bAddFinalSpecifier && Struct.IsFinal() ? " final" : "",
	                          bHasValidSuper ? (" : public " + UniqueSuperName) : "");

	MemberManager Members = Struct.GetMembers();

	const bool bHasStaticClass = (bIsClass && Struct.IsUnrealStruct());

	/*
	 * Must agree with GenerateMembers' own decision about whether it will actually emit a trailing
	 * pad member: that's based on the *unaligned* size minus EffectiveSuperSize, not on
	 * StructSizeWithoutSuper (which is derived from the *aligned* StructSize instead). Using the
	 * aligned-size-based gap here let a struct that GenerateMembers would still fill (eg. a 1-byte
	 * gap against an 8-byte-aligned non-empty ancestor) get skipped entirely -- "public:" and the
	 * GenerateMembers() call below never even ran, so no fix inside GenerateMembers could apply.
	 */
	const bool bHasMembers           = Members.HasMembers() || (Struct.GetUnalignedSize() - EffectiveSuperSize) > 0;
	const bool bHasFunctions         = (Members.HasFunctions() && !Struct.IsFunction()) || bHasStaticClass;
	const bool bShouldAddConstructor = !bIsUnion && !Members.HasPredefinedConstructor();

	const bool bHasEngineFieldAccessors = !Struct.IsFunction() && CppGeneratorUtils::HasEngineFieldAccessors(UniqueName, Members);

	// Lets the layout assertions below reach the private hooked fields.
	if (bHasEngineFieldAccessors)
		StructFile << "\ttemplate<typename> friend struct TLayoutAsserts;\n\n";

	if (bHasMembers || bHasFunctions || bShouldAddConstructor)
		StructFile << "public:\n";

	if (bShouldAddConstructor)
	{
		StructFile << "\t" << Utils::String::SubstrAfterLast(UniqueName, "::") << "() {}\n\n";
	}

	if (bHasMembers)
	{
		StructFile << GenerateMembers(Struct, Members, EffectiveSuperSize, SuperLastMemberEnd, SuperAlignment, PackageIndex);

		if (bHasFunctions || bHasEngineFieldAccessors)
			StructFile << "\npublic:\n";
	}

	if (bHasEngineFieldAccessors)
	{
		StructFile << CppGeneratorUtils::GenerateEngineFieldAccessorFunctions(UniqueName, Members);

		if (bHasFunctions)
			StructFile << '\n';
	}

	if (bHasFunctions)
	{
		StreamType& FuncParamsAssertionFile = MD7::Globals::GSettings.Debug.bGenerateAssertionFile ? AssertionFile : ParamFile;

		StructFile << GenerateFunctions(Struct, Members, UniqueName, FunctionFile, ParamFile, FuncParamsAssertionFile);
	}

	StructFile << "};\n";

	if (bIsPacked)
		StructFile << "#pragma pack(pop)\n";

	if (MD7::Globals::GSettings.Debug.bGenerateAssertionFile)
	{
		if (bIsTemplatedType)
			return;

		const std::string AssertionMacroName = GetAssertionMacroString(UniqueName);

		// Place the macro below the struct so members etc. are verified
		StructFile << "#if defined(__clang__) || defined(__GNUC__)\n"
		              "#pragma GCC diagnostic push\n"
		              "#pragma GCC diagnostic ignored \"-Winvalid-offsetof\"\n"
		              "#endif\n";

		if (bHasEngineFieldAccessors)
			StructFile << "template<> struct TLayoutAsserts<" << UniqueName << "> { " << AssertionMacroName << "; };\n";
		else
			StructFile << AssertionMacroName << ";\n";

		StructFile << "#if defined(__clang__) || defined(__GNUC__)\n"
		              "#pragma GCC diagnostic pop\n"
		              "#endif\n";

		// Start definition of one macro for struct-size/-alignment and member-offset assertions
		AssertionFile << "#define " << AssertionMacroName << " \\\n";
	}

	const char* AssertionNewLineStr = MD7::Globals::GSettings.Debug.bGenerateAssertionFile ? " \\\n" : "\n";

	const bool bWrapInlineAssertions = bHasEngineFieldAccessors && !bIsTemplatedType && !MD7::Globals::GSettings.Debug.bGenerateAssertionFile && (MD7::Globals::GSettings.Debug.bGenerateInlineAssertionsForStructSize || MD7::Globals::GSettings.Debug.bGenerateInlineAssertionsForStructMembers);

	if (bWrapInlineAssertions)
		AssertionFile << "template<> struct TLayoutAsserts<" << UniqueName << ">\n{\n";

	if (MD7::Globals::GSettings.Debug.bGenerateInlineAssertionsForStructSize || MD7::Globals::GSettings.Debug.bGenerateAssertionFile)
	{
		if (bIsTemplatedType)
			return;

		const int32 StructSize = Struct.GetSize();

		// Alignment assertions
		AssertionFile << fmt::format("static_assert(alignof({0}) == 0x{1:06X}, \"Wrong alignment on {0}\");{2}", UniqueName, Struct.GetAlignment(), AssertionNewLineStr);

		// Size assertions
		AssertionFile << fmt::format("static_assert(sizeof({}) == 0x{:06X}, \"Wrong size on {}\");{}", UniqueName, StructSize, UniqueName, AssertionNewLineStr);
	}

	if (MD7::Globals::GSettings.Debug.bGenerateInlineAssertionsForStructMembers || MD7::Globals::GSettings.Debug.bGenerateAssertionFile)
	{
		if (!MD7::Globals::GSettings.Debug.bGenerateAssertionFile)
		{
			AssertionFile << "#if defined(__clang__) || defined(__GNUC__)\n"
			                 "#pragma GCC diagnostic push\n"
			                 "#pragma GCC diagnostic ignored \"-Winvalid-offsetof\"\n"
			                 "#endif\n";
		}

		for (const PropertyWrapper& Member : Members.IterateMembers())
		{
			if (Member.IsBitField() || Member.IsZeroSizedMember() || Member.IsStatic())
				continue;

			// An unresolved offset formats as "0x-00001", which is not a C++ literal and costs the
			// whole SDK its compile. The member is emitted regardless, so skip only its assertion.
			if (Member.GetOffset() < 0)
			{
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "GenerateStruct: '{}::{}' has no resolved offset - its assertion is omitted.\n", UniqueName, Member.GetName());
				continue;
			}

			AssertionFile << fmt::format("static_assert(offsetof({0}, {1}) == 0x{2:06X}, \"Member \'{0}::{1}\' has a wrong offset!\");{3}", UniqueName, Member.GetName(), Member.GetOffset(), AssertionNewLineStr);
		}

		if (!MD7::Globals::GSettings.Debug.bGenerateAssertionFile)
		{
			AssertionFile << "#if defined(__clang__) || defined(__GNUC__)\n"
			                 "#pragma GCC diagnostic pop\n"
			                 "#endif\n";
		}
	}

	if (bWrapInlineAssertions)
		AssertionFile << "};\n";

	if (MD7::Globals::GSettings.Debug.bGenerateAssertionFile)
	{
		AssertionFile << '\n';
	}
}

void CppGenerator::GenerateEnum(const EnumWrapper& Enum, StreamType& StructFile)
{
	if (!Enum.IsValid())
		return;

	const std::string UnderlyingType = GetEnumUnderlayingType(Enum);
	const uint8_t TypeSize           = Enum.GetUnderlyingTypeSize();
	const bool bIsSigned             = Enum.IsUnderlyingTypeSigned();
	const uint8_t TypeBits           = TypeSize * 8;

	uint64_t UTypeMax;
	int64_t STypeMin, STypeMax;

	if (TypeBits >= 64)
	{
		UTypeMax = UINT64_MAX;
		STypeMin = INT64_MIN;
		STypeMax = INT64_MAX;
	}
	else
	{
		UTypeMax = (1ULL << TypeBits) - 1;
		STypeMax = (1LL << (TypeBits - 1)) - 1;
		STypeMin = -(1LL << (TypeBits - 1));
	}

	CollisionInfoIterator EnumValueIterator = Enum.GetMembers();

	int32 NumValues = 0x0;
	std::string MemberString;

	for (const EnumCollisionInfo& Info : EnumValueIterator)
	{
		const uint64_t UVal = Info.GetValue();
		const int64_t SVal  = static_cast<int64_t>(UVal);

		const bool bOutOfRange = bIsSigned ? (SVal < STypeMin || SVal > STypeMax) : (UVal > UTypeMax);

		NumValues++;
		MemberString += MakeEnumMemberString(Info.GetUniqueName(), bIsSigned ? std::to_string(SVal) : std::to_string(UVal), UnderlyingType, bOutOfRange);
	}

	if (!MemberString.empty()) [[likely]]
		MemberString.pop_back();

	StructFile << fmt::format(R"(
// {}
// NumValues: 0x{:04X}
enum class {} : {}
{{
{}
}};
)",
	                          Enum.GetFullName(),
	                          NumValues,
	                          GetEnumPrefixedName(Enum),
	                          UnderlyingType,
	                          MemberString);
}

std::string CppGenerator::GetStructPrefixedName(const StructWrapper& Struct)
{
	if (Struct.IsFunction())
	{
		const UEStruct Owner = Struct.GetUnrealStruct().GetOuter().Cast<UEStruct>();
		if (Owner)
		{
			StructWrapper OwnerWrapper(Owner);
			auto [ValidName, bIsUnique] = OwnerWrapper.GetUniqueName();
			if (bIsUnique)
				return ValidName + "_" + Struct.GetName();

			return PackageManager::GetName(Owner.GetPackageIndex()) + "__" + ValidName + "_" + Struct.GetName();
		}
		return Struct.GetUnrealStruct().GetOuter().GetValidName() + "_" + Struct.GetName();
	}

	auto [ValidName, bIsUnique] = Struct.GetUniqueName();

	if (bIsUnique) [[likely]]
		return ValidName;

	/* Package::FStructName */
	return PackageManager::GetName(Struct.GetUnrealStruct().GetPackageIndex()) + "::" + ValidName;
}

std::string CppGenerator::GetEnumPrefixedName(const EnumWrapper& Enum)
{
	auto [ValidName, bIsUnique] = Enum.GetUniqueName();

	if (bIsUnique) [[likely]]
		return ValidName;

	/* Package::ESomeEnum */
	return PackageManager::GetName(Enum.GetUnrealEnum().GetPackageIndex()) + "::" + ValidName;
}

std::string CppGenerator::GetEnumUnderlayingType(const EnumWrapper& Enum)
{
	static constexpr std::array<const char*, 8> UnderlayingTypesBySize = {
	    "int8",
	    "int16",
	    "int32",
	    "int64",
	    "uint8",
	    "uint16",
	    "uint32",
	    "uint64",
	};

	const uint8_t Index = std::countr_zero(Enum.GetUnderlyingTypeSize()) + (Enum.IsUnderlyingTypeSigned() ? 0 : 4);

	return Index <= 7 ? UnderlayingTypesBySize[Index] : "uint8";
}

std::string CppGenerator::GetEnumForcedSizeType(const EnumWrapper& Enum, const uint8_t PropertySize)
{
	static constexpr std::array<const char*, 8> UnderlayingTypesBySize = {
	    "T1ByteSignedEnum",
	    "T2ByteSignedEnum",
	    "T4ByteSignedEnum",
	    "T8ByteSignedEnum",
	    "T1ByteEnum",
	    "T2ByteEnum",
	    "T4ByteEnum",
	    "T8ByteEnum",
	};

	const uint8_t Index = std::countr_zero(PropertySize) + (Enum.IsUnderlyingTypeSigned() ? 0 : 4);

	if (Index > 7)
		return fmt::format("T1ByteEnum<{}>", GetEnumPrefixedName(Enum));

	return fmt::format("{}<{}>", UnderlayingTypesBySize[Index], GetEnumPrefixedName(Enum));
}

std::string CppGenerator::GetAssertionMacroString(const std::string& PrefixedStructUniqueName)
{
	std::string MacroStructName = PrefixedStructUniqueName;
	std::replace(MacroStructName.begin(), MacroStructName.end(), ':', '_');

	return MD7::Globals::GSettings.Debug.AssertionMacroPrefix + MacroStructName;
}

std::string CppGenerator::GetCycleFixupType(const StructWrapper& Struct, bool bIsForInheritance)
{
	static int32 UObjectSize = 0x0;
	static int32 AActorSize  = 0x0;

	if (UObjectSize == 0x0 || AActorSize == 0x0)
	{
		UObjectSize = StructWrapper(ObjectArray::FindClassFast("Object")).GetSize();
		AActorSize  = StructWrapper(ObjectArray::FindClassFast("Actor")).GetSize();
	}

	/* Predefined structs can not be cyclic, unless you did something horribly wrong when defining the predefined struct! */
	if (!Struct.IsUnrealStruct())
		return "Invalid+Fixup+Type";

	/* ToDo: find out if we need to differ between using Unaligned-/Aligned-Size on Inheritance/Members */
	const int32 OwnSize = Struct.GetUnalignedSize();
	const int32 Align   = Struct.GetAlignment();

	std::string Name = GetStructPrefixedName(Struct);

	/* For structs the fixup is always the same, so we handle them before classes */
	if (!Struct.IsClass())
		return fmt::format("TStructCycleFixup<struct {}, 0x{:04X}, 0x{:02X}>", Name, OwnSize, Align);

	const bool bIsActor = Struct.GetUnrealStruct().IsA(EClassCastFlags::Actor);

	if (bIsActor)
		return fmt::format("TActorBasedCycleFixup<class {}, 0x{:04X}, 0x{:02X}>", Name, (OwnSize - AActorSize), Align);

	return fmt::format("TObjectBasedCycleFixup<class {}, 0x{:04X}, 0x{:02X}>", Name, (OwnSize - UObjectSize), Align);
}

std::string CppGenerator::GetMemberTypeString(const PropertyWrapper& MemberWrapper, int32 PackageIndex, bool bAllowForConstPtrMembers)
{
	if (!MemberWrapper.IsUnrealProperty())
	{
		if (MemberWrapper.IsStatic() && !MemberWrapper.IsZeroSizedMember())
			return "static " + MemberWrapper.GetType();

		return MemberWrapper.GetType();
	}

	return GetMemberTypeString(MemberWrapper.GetUnrealProperty(), PackageIndex, bAllowForConstPtrMembers);
}

std::string CppGenerator::GetMemberTypeString(UEProperty Member, int32 PackageIndex, bool bAllowForConstPtrMembers)
{
	static auto IsMemberPtr = [](UEProperty Mem) -> bool
	{
		if (Mem.IsA(EClassCastFlags::ClassProperty))
			return !Mem.HasPropertyFlags(EPropertyFlags::UObjectWrapper);

		return Mem.IsA(EClassCastFlags::ObjectProperty);
	};

	if (bAllowForConstPtrMembers && Member.HasPropertyFlags(EPropertyFlags::ConstParm) && IsMemberPtr(Member))
		return "const " + GetMemberTypeStringWithoutConst(Member, PackageIndex);

	return GetMemberTypeStringWithoutConst(Member, PackageIndex);
}

std::string CppGenerator::GetMemberTypeStringWithoutConst(UEProperty Member, int32 PackageIndex, bool* bOutIsUnknownProperty)
{
	auto [Class, FieldClass] = Member.GetClass();

	EClassCastFlags Flags = Class ? Class.GetCastFlags() : FieldClass.GetCastFlags();

	if (Flags & EClassCastFlags::ByteProperty)
	{
		if (UEEnum Enum = Member.Cast<UEByteProperty>().GetEnum())
		{
			EnumWrapper WrappedEnum = EnumWrapper(Enum);

			if (WrappedEnum.GetUnderlyingTypeSize() > sizeof(uint8))
				return GetEnumForcedSizeType(WrappedEnum, sizeof(uint8));

			return GetEnumPrefixedName(WrappedEnum);
		}

		return "uint8";
	}
	else if (Flags & EClassCastFlags::UInt16Property)
	{
		return "uint16";
	}
	else if (Flags & EClassCastFlags::UInt32Property)
	{
		return "uint32";
	}
	else if (Flags & EClassCastFlags::UInt64Property)
	{
		return "uint64";
	}
	else if (Flags & EClassCastFlags::Int8Property)
	{
		return "int8";
	}
	else if (Flags & EClassCastFlags::Int16Property)
	{
		return "int16";
	}
	else if (Flags & EClassCastFlags::IntProperty)
	{
		return "int32";
	}
	else if (Flags & EClassCastFlags::Int64Property)
	{
		return "int64";
	}
	else if (Flags & EClassCastFlags::FloatProperty)
	{
		return "float";
	}
	else if (Flags & EClassCastFlags::DoubleProperty)
	{
		return "double";
	}
	else if (Flags & EClassCastFlags::ClassProperty)
	{
		if (Member.HasPropertyFlags(EPropertyFlags::UObjectWrapper))
			return fmt::format("TSubclassOf<class {}>", GetStructPrefixedName(Member.Cast<UEClassProperty>().GetMetaClass()));

		return "class UClass*";
	}
	else if (Flags & EClassCastFlags::NameProperty)
	{
		return "class FName";
	}
	else if (Flags & EClassCastFlags::StrProperty)
	{
		return "class FString";
	}
	else if (Flags & EClassCastFlags::TextProperty)
	{
		return "class FText";
	}
	else if (Flags & EClassCastFlags::BoolProperty)
	{
		return Member.Cast<UEBoolProperty>().IsNativeBool() ? "bool" : CppGeneratorUtils::GetTypeFromSize(Member.GetSize());
	}
	else if (Flags & EClassCastFlags::StructProperty)
	{
		const StructWrapper& UnderlayingStruct = Member.Cast<UEStructProperty>().GetUnderlayingStruct();

		if (UnderlayingStruct.IsCyclicWithPackage(PackageIndex)) [[unlikely]]
			return fmt::format("{}", GetCycleFixupType(UnderlayingStruct, false));

		return fmt::format("struct {}", GetStructPrefixedName(UnderlayingStruct));
	}
	else if (Flags & EClassCastFlags::ArrayProperty)
	{
		return fmt::format("TArray<{}>", GetMemberTypeStringWithoutConst(Member.Cast<UEArrayProperty>().GetInnerProperty(), PackageIndex));
	}
	else if (Flags & EClassCastFlags::WeakObjectProperty)
	{
		if (UEClass PropertyClass = Member.Cast<UEWeakObjectProperty>().GetPropertyClass())
			return fmt::format("TWeakObjectPtr<class {}>", GetStructPrefixedName(PropertyClass));

		return "TWeakObjectPtr<class UObject>";
	}
	else if (Flags & EClassCastFlags::LazyObjectProperty)
	{
		if (UEClass PropertyClass = Member.Cast<UELazyObjectProperty>().GetPropertyClass())
			return fmt::format("TLazyObjectPtr<class {}>", GetStructPrefixedName(PropertyClass));

		return "TLazyObjectPtr<class UObject>";
	}
	else if (Flags & EClassCastFlags::SoftClassProperty)
	{
		if (UEClass PropertyClass = Member.Cast<UESoftClassProperty>().GetPropertyClass())
			return fmt::format("TSoftClassPtr<class {}>", GetStructPrefixedName(PropertyClass));

		return "TSoftClassPtr<class UObject>";
	}
	else if (Flags & EClassCastFlags::SoftObjectProperty)
	{
		if (UEClass PropertyClass = Member.Cast<UESoftObjectProperty>().GetPropertyClass())
			return fmt::format("TSoftObjectPtr<class {}>", GetStructPrefixedName(PropertyClass));

		return "TSoftObjectPtr<class UObject>";
	}
	else if (Flags & EClassCastFlags::ObjectProperty)
	{
		if (UEClass PropertyClass = Member.Cast<UEObjectProperty>().GetPropertyClass())
			return fmt::format("class {}*", GetStructPrefixedName(PropertyClass));

		return "class UObject*";
	}
	else if (MD7::Globals::GSettings.EngineCore.bEnableEncryptedObjectPropertySupport && Flags & EClassCastFlags::ObjectPropertyBase)
	{
		if (UEClass PropertyClass = Member.Cast<UEObjectProperty>().GetPropertyClass())
			return fmt::format("TEncryptedObjPtr<class {}>", GetStructPrefixedName(PropertyClass));

		return "TEncryptedObjPtr<class UObject>";
	}
	else if (Flags & EClassCastFlags::MapProperty)
	{
		UEMapProperty MemberAsMapProperty = Member.Cast<UEMapProperty>();

		// A TArray-sized map is the compact hash container; the sparse TMap is larger on every architecture.
		const char* MapType = Member.GetSize() == static_cast<int32>(sizeof(TArray<int>)) ? "TCompactMap" : "TMap";

		return fmt::format("{}<{}, {}>", MapType, GetMemberTypeStringWithoutConst(MemberAsMapProperty.GetKeyProperty(), PackageIndex), GetMemberTypeStringWithoutConst(MemberAsMapProperty.GetValueProperty(), PackageIndex));
	}
	else if (Flags & EClassCastFlags::SetProperty)
	{
		const char* SetType = Member.GetSize() == static_cast<int32>(sizeof(TArray<int>)) ? "TCompactSet" : "TSet";

		return fmt::format("{}<{}>", SetType, GetMemberTypeStringWithoutConst(Member.Cast<UESetProperty>().GetElementProperty(), PackageIndex));
	}
	else if (Flags & EClassCastFlags::EnumProperty)
	{
		if (UEEnum Enum = Member.Cast<UEEnumProperty>().GetEnum())
		{
			EnumWrapper WrappedEnum = EnumWrapper(Enum);

			if (WrappedEnum.GetUnderlyingTypeSize() != Member.GetSize())
				return GetEnumForcedSizeType(WrappedEnum, Member.GetSize());

			return GetEnumPrefixedName(WrappedEnum);
		}

		return GetMemberTypeStringWithoutConst(Member.Cast<UEEnumProperty>().GetUnderlayingProperty(), PackageIndex);
	}
	else if (Flags & EClassCastFlags::InterfaceProperty)
	{
		if (UEClass PropertyClass = Member.Cast<UEInterfaceProperty>().GetPropertyClass())
			return fmt::format("TScriptInterface<class {}>", GetStructPrefixedName(PropertyClass));

		return "TScriptInterface<class IInterface>";
	}
	else if (Flags & EClassCastFlags::DelegateProperty)
	{
		if (UEFunction SignatureFunc = Member.Cast<UEDelegateProperty>().GetSignatureFunction()) [[likely]]
			return fmt::format("TDelegate<{}>", GetFunctionSignature(SignatureFunc));

		return "TDelegate<void()>";
	}
	else if (Flags & EClassCastFlags::MulticastInlineDelegateProperty)
	{
		if (UEFunction SignatureFunc = Member.Cast<UEMulticastInlineDelegateProperty>().GetSignatureFunction()) [[likely]]
			return fmt::format("TMulticastInlineDelegate<{}>", GetFunctionSignature(SignatureFunc));

		return "TMulticastInlineDelegate<void()>";
	}
	else if (Flags & EClassCastFlags::FieldPathProperty)
	{
		if (InternalSettings::bIsObjPtrInsteadOfFieldPathProperty)
		{
			if (UEClass PropertyClass = Member.Cast<UEObjectProperty>().GetPropertyClass())
				return fmt::format("class {}*", GetStructPrefixedName(PropertyClass));

			return "class UObject*";
		}

		return fmt::format("TFieldPath<class {}>", Member.Cast<UEFieldPathProperty>().GetFieldClass().GetCppName());
	}
	else if (Flags & EClassCastFlags::OptionalProperty)
	{
		UEProperty ValueProperty = Member.Cast<UEOptionalProperty>().GetValueProperty();

		/* Check if there is an additional 'bool' flag in the TOptional to check if the value is set */
		if (Member.GetSize() > ValueProperty.GetSize()) [[likely]]
			return fmt::format("TOptional<{}>", GetMemberTypeStringWithoutConst(ValueProperty, PackageIndex));

		return fmt::format("TOptional<{}, true>", GetMemberTypeStringWithoutConst(ValueProperty, PackageIndex));
	}
	else if (Flags & EClassCastFlags::Utf8StrProperty)
	{
		return "FUtf8String";
	}
	else if (Flags & EClassCastFlags::AnsiStrProperty)
	{
		return "FAnsiString";
	}
	else
	{
		if (bOutIsUnknownProperty)
			*bOutIsUnknownProperty = true;

		/* When changing this also change 'GetUnknownProperties()' */
		return (Class ? Class.GetCppName() : FieldClass.GetCppName()) + "_";
	}
}

// Follows the branch order of GetMemberTypeStringWithoutConst, so a property is classified the same way it is printed.
void CppGenerator::CollectNamedStructs(UEProperty Member, std::unordered_set<int32>& OutStructIndices)
{
	if (!Member)
		return;

	auto [Class, FieldClass] = Member.GetClass();

	const EClassCastFlags Flags = Class ? Class.GetCastFlags() : FieldClass.GetCastFlags();

	const auto AddStruct = [&OutStructIndices](UEStruct Struct)
	{
		if (Struct)
			OutStructIndices.insert(Struct.GetIndex());
	};

	const auto AddSignatureParams = [&OutStructIndices](UEFunction SignatureFunc)
	{
		if (!SignatureFunc)
			return;

		for (UEProperty Param : SignatureFunc.GetProperties())
			CollectNamedStructs(Param, OutStructIndices);
	};

	// Operator & on cast flags tests that every bit of the right operand is set, so each flag is tested alone.
	constexpr std::array NamelessFlags = {EClassCastFlags::ByteProperty, EClassCastFlags::UInt16Property, EClassCastFlags::UInt32Property, EClassCastFlags::UInt64Property,
	                                      EClassCastFlags::Int8Property, EClassCastFlags::Int16Property, EClassCastFlags::IntProperty, EClassCastFlags::Int64Property,
	                                      EClassCastFlags::FloatProperty, EClassCastFlags::DoubleProperty};

	if (std::any_of(NamelessFlags.begin(), NamelessFlags.end(), [Flags](EClassCastFlags Flag) { return Flags & Flag; }))
		return;

	if (Flags & EClassCastFlags::ClassProperty)
	{
		if (Member.HasPropertyFlags(EPropertyFlags::UObjectWrapper))
			AddStruct(Member.Cast<UEClassProperty>().GetMetaClass());
	}
	else if (Flags & EClassCastFlags::NameProperty || Flags & EClassCastFlags::StrProperty || Flags & EClassCastFlags::TextProperty || Flags & EClassCastFlags::BoolProperty)
	{
		// Printed as engine types declared in Basic.hpp.
	}
	else if (Flags & EClassCastFlags::StructProperty)
	{
		AddStruct(Member.Cast<UEStructProperty>().GetUnderlayingStruct());
	}
	else if (Flags & EClassCastFlags::ArrayProperty)
	{
		CollectNamedStructs(Member.Cast<UEArrayProperty>().GetInnerProperty(), OutStructIndices);
	}
	else if (Flags & EClassCastFlags::WeakObjectProperty || Flags & EClassCastFlags::LazyObjectProperty || Flags & EClassCastFlags::SoftClassProperty || Flags & EClassCastFlags::SoftObjectProperty ||
	         Flags & EClassCastFlags::ObjectProperty)
	{
		AddStruct(Member.Cast<UEObjectProperty>().GetPropertyClass());
	}
	else if (MD7::Globals::GSettings.EngineCore.bEnableEncryptedObjectPropertySupport && Flags & EClassCastFlags::ObjectPropertyBase)
	{
		AddStruct(Member.Cast<UEObjectProperty>().GetPropertyClass());
	}
	else if (Flags & EClassCastFlags::MapProperty)
	{
		CollectNamedStructs(Member.Cast<UEMapProperty>().GetKeyProperty(), OutStructIndices);
		CollectNamedStructs(Member.Cast<UEMapProperty>().GetValueProperty(), OutStructIndices);
	}
	else if (Flags & EClassCastFlags::SetProperty)
	{
		CollectNamedStructs(Member.Cast<UESetProperty>().GetElementProperty(), OutStructIndices);
	}
	else if (Flags & EClassCastFlags::EnumProperty)
	{
		// An enum property names no struct, its underlying property is an integer.
	}
	else if (Flags & EClassCastFlags::InterfaceProperty)
	{
		AddStruct(Member.Cast<UEInterfaceProperty>().GetPropertyClass());
	}
	else if (Flags & EClassCastFlags::DelegateProperty)
	{
		AddSignatureParams(Member.Cast<UEDelegateProperty>().GetSignatureFunction());
	}
	else if (Flags & EClassCastFlags::MulticastInlineDelegateProperty)
	{
		AddSignatureParams(Member.Cast<UEMulticastInlineDelegateProperty>().GetSignatureFunction());
	}
	else if (Flags & EClassCastFlags::FieldPathProperty)
	{
		if (InternalSettings::bIsObjPtrInsteadOfFieldPathProperty)
			AddStruct(Member.Cast<UEObjectProperty>().GetPropertyClass());
	}
	else if (Flags & EClassCastFlags::OptionalProperty)
	{
		CollectNamedStructs(Member.Cast<UEOptionalProperty>().GetValueProperty(), OutStructIndices);
	}
}

std::string CppGenerator::GetFunctionSignature(StructWrapper Func)
{
	std::string RetType = "void";

	std::string OutParameters;

	bool bIsFirstParam = true;

	MemberManager Members = Func.GetMembers();

	for (PropertyWrapper Param : Members.IterateMembers())
	{
		std::string Type = GetMemberTypeString(Param);

		const bool bIsConst = Param.HasPropertyFlags(EPropertyFlags::ConstParm);

		if (Param.HasPropertyFlags(EPropertyFlags::ReturnParm))
		{
			if (bIsConst)
				RetType = "const " + Type;

			continue;
		}

		const bool bIsRef      = Param.HasPropertyFlags(EPropertyFlags::ReferenceParm);
		const bool bIsOut      = bIsRef || Param.HasPropertyFlags(EPropertyFlags::OutParm);
		const bool bIsMoveType = Param.IsType(EClassCastFlags::StructProperty | EClassCastFlags::ArrayProperty | EClassCastFlags::StrProperty | EClassCastFlags::MapProperty | EClassCastFlags::SetProperty);

		if (bIsConst && (!bIsOut || bIsRef))
			Type = "const " + Type;

		if (bIsOut)
			Type += bIsRef ? '&' : '*';

		if (!bIsOut && !bIsRef && bIsMoveType)
		{
			Type += "&";

			if (!bIsConst)
				Type = "const " + Type;
		}

		std::string ParamName = Param.GetName();

		if (!bIsFirstParam)
			OutParameters += ", ";

		OutParameters += Type + " " + ParamName;

		bIsFirstParam = false;
	}

	return RetType + "(" + OutParameters + ")";
}

UEClass CppGenerator::GetStringToNameOwner()
{
	if (const UEClass KismetStringLibrary = ObjectArray::FindClassFast("KismetStringLibrary"))
		return KismetStringLibrary;

	// Some games rename the library class; the function keeps its name.
	if (const UEFunction ConvStringToName = ObjectArray::FindObjectFast<UEFunction>("Conv_StringToName", EClassCastFlags::Function))
		return ConvStringToName.GetOuter().Cast<UEClass>();

	return UEClass();
}

std::unordered_map<std::string, UEProperty> CppGenerator::GetUnknownProperties()
{
	std::unordered_map<std::string, UEProperty> PropertiesWithNames;

	const int MaxNumObjectsConsidered = ObjectArray::Num();
	int NumObjectsConsidered          = 0;

	for (UEObject Obj : ObjectArray())
	{
		if (NumObjectsConsidered++ >= MaxNumObjectsConsidered)
			break;

		if (!Obj.IsA(EClassCastFlags::Struct))
			continue;

		for (UEProperty Prop : Obj.Cast<UEStruct>().GetProperties())
		{
			bool bIsUnknownProperty    = false;
			const std::string TypeName = GetMemberTypeStringWithoutConst(Prop, -1, &bIsUnknownProperty);

			if (bIsUnknownProperty)
				PropertiesWithNames[TypeName] = Prop;
		}
	}

	return PropertiesWithNames;
}

void CppGenerator::GeneratePropertyFixupFile(StreamType& PropertyFixup)
{
	WriteFileHead(PropertyFixup, nullptr, EFileType::PropertyFixup, "PROPERTY-FIXUP");

	std::unordered_map<std::string, UEProperty> UnknownProperties = GetUnknownProperties();

	for (const auto& [Name, Property] : UnknownProperties)
	{
		PropertyFixup << fmt::format("\nclass alignas(0x{:02X}) {}\n{{\n\tunsigned char Pad[0x{:X}];\n}};\n", Property.GetAlignment(), Name, Property.GetSize());
	}

	WriteFileEnd(PropertyFixup, EFileType::PropertyFixup);
}

void CppGenerator::GenerateEnumFwdDeclarations(StreamType& ClassOrStructFile, PackageInfoHandle Package, bool bIsClassFile)
{
	const std::vector<std::pair<int32, bool>>& FwdDeclarations = Package.GetEnumForwardDeclarations();

	for (const auto [EnumIndex, bIsForClassFile] : FwdDeclarations)
	{
		if (bIsForClassFile != bIsClassFile)
			continue;

		EnumWrapper Enum = EnumWrapper(ObjectArray::GetByIndex<UEEnum>(EnumIndex));

		ClassOrStructFile << fmt::format("enum class {} : {};\n", GetEnumPrefixedName(Enum), GetEnumUnderlayingType(Enum));
	}
}

void CppGenerator::GenerateNameCollisionsInl(StreamType& NameCollisionsFile)
{
	// const auto& CppSettings = MD7::Globals::GSettings.CppGenerator;

	WriteFileHead(NameCollisionsFile, nullptr, EFileType::NameCollisionsInl, "FORWARD DECLARATIONS");

	const StructManager::OverrideMapType& StructInfoMap = StructManager::GetStructInfos();
	const EnumManager::OverrideMaptType& EnumInfoMap    = EnumManager::GetEnumInfos();

	std::unordered_map<int32 /* PackageIdx */, std::pair<std::string, int32>> PackagesAndForwardDeclarations;
	std::unordered_set<int32> StructsNamedInNamespaces;

	for (const auto& [Index, Info] : StructInfoMap)
	{
		if (StructManager::IsStructNameUnique(Info.Name))
			continue;

		UEStruct Struct = ObjectArray::GetByIndex<UEStruct>(Index);

		if (Struct.IsA(EClassCastFlags::Function))
			continue;

		auto& [ForwardDeclarations, Count] = PackagesAndForwardDeclarations[Struct.GetPackageIndex()];

		ForwardDeclarations += fmt::format("\t{} {};\n", Struct.IsA(EClassCastFlags::Class) ? "class" : "struct", Struct.GetCppName());
		Count++;

		for (UEProperty Property : Struct.GetProperties())
			CollectNamedStructs(Property, StructsNamedInNamespaces);

		for (UEFunction Func : Struct.GetFunctions())
		{
			for (UEProperty Param : Func.GetProperties())
				CollectNamedStructs(Param, StructsNamedInNamespaces);
		}
	}

	/*
	 * "class X*" inside a package namespace, or in the Params of that namespace's functions, declares a new X in that
	 * namespace unless an X is already visible. Declaring the SDK-scope types first makes those references name them.
	 */
	std::vector<std::string> SdkScopeDeclarations;

	for (const int32 Index : StructsNamedInNamespaces)
	{
		UEStruct Struct = ObjectArray::GetByIndex<UEStruct>(Index);

		if (!Struct || Struct.IsA(EClassCastFlags::Function))
			continue;

		const StructWrapper Wrapper(Struct);

		if (!Wrapper.GetUniqueName().second)
			continue;

		SdkScopeDeclarations.push_back(fmt::format("{} {};", Struct.IsA(EClassCastFlags::Class) ? "class" : "struct", GetStructPrefixedName(Wrapper)));
	}

	std::sort(SdkScopeDeclarations.begin(), SdkScopeDeclarations.end());

	if (!SdkScopeDeclarations.empty())
		NameCollisionsFile << "\n";

	for (const std::string& Declaration : SdkScopeDeclarations)
		NameCollisionsFile << Declaration << "\n";

	for (const auto& [Index, Info] : EnumInfoMap)
	{
		if (EnumManager::IsEnumNameUnique(Info))
			continue;

		UEEnum Enum = ObjectArray::GetByIndex<UEEnum>(Index);

		auto& [ForwardDeclarations, Count] = PackagesAndForwardDeclarations[Enum.GetPackageIndex()];

		ForwardDeclarations += fmt::format("\tenum class {} : {};\n", EnumWrapper(Enum).GetUniqueName().first, GetEnumUnderlayingType(Enum));
		Count++;
	}

	bool bHasSingleLineForwardDeclarations = false;

	for (const auto& [PackageIndex, ForwardDeclarations] : PackagesAndForwardDeclarations)
	{
		std::string ForwardDeclString = ForwardDeclarations.first.substr(0, ForwardDeclarations.first.size() - 1);
		std::string PackageName       = PackageManager::GetName(PackageIndex);

		/* Only print packages with a single forward declaration at first */
		if (ForwardDeclarations.second > 1)
			continue;

		bHasSingleLineForwardDeclarations = true;

		NameCollisionsFile << fmt::format("\nnamespace {} {{ {} }}\n", PackageName, ForwardDeclString.c_str() + 1);
	}

	if (bHasSingleLineForwardDeclarations)
		NameCollisionsFile << "\n";

	for (const auto& [PackageIndex, ForwardDeclarations] : PackagesAndForwardDeclarations)
	{
		std::string ForwardDeclString = ForwardDeclarations.first.substr(0, ForwardDeclarations.first.size() - 1);
		std::string PackageName       = PackageManager::GetName(PackageIndex);

		/* Now print all packages with several forward declarations */
		if (ForwardDeclarations.second <= 1)
			continue;

		NameCollisionsFile << fmt::format(R"(
namespace {}
{{
{}
}}
)",
		                                  PackageName,
		                                  ForwardDeclString);
	}

	WriteFileEnd(NameCollisionsFile, EFileType::NameCollisionsInl);
}

void CppGenerator::GenerateDebugAssertions(StreamType& AssertionStream)
{
	WriteFileHead(AssertionStream, nullptr, EFileType::DebugAssertions, "Debug assertions to verify member-offsets and struct-sizes");

	auto GenerateAssertionsForStruct = [](StreamType& AssertionStream, const StructWrapper& Struct, const std::string& ParamStructName = "")
	{
		const std::string UniquePrefixedName = ParamStructName.empty() ? GetStructPrefixedName(Struct) : ParamStructName;

		AssertionStream << fmt::format("\\\n/* {} {} */ \\\n", (Struct.IsClass() ? "class" : "struct"), UniquePrefixedName);

		// Alignment assertions
		AssertionStream << fmt::format("static_assert(alignof({}) == 0x{:06X}); \\\n", UniquePrefixedName, Struct.GetAlignment());

		const int32 StructSize = Struct.GetSize();

		// Size assertions
		AssertionStream << fmt::format("static_assert(sizeof({}) == 0x{:06X}); \\\n", UniquePrefixedName, StructSize);

		AssertionStream << "\\\n";

		// Member offset assertions
		const MemberManager Members = Struct.GetMembers();

		for (const PropertyWrapper& Member : Members.IterateMembers())
		{
			if (Member.IsStatic() || Member.IsZeroSizedMember() || Member.IsBitField())
				continue;

			AssertionStream << fmt::format("static_assert(offsetof({}, {}) == 0x{:06X}); \\\n", UniquePrefixedName, Member.GetName(), Member.GetOffset());
		}

		AssertionStream << "\\\n";
	};

	DependencyManager::OnVisitCallbackType GenerateStructAssertionsCallback = [&AssertionStream, GenerateAssertionsForStruct](int32 Index) -> void
	{
		GenerateAssertionsForStruct(AssertionStream, ObjectArray::GetByIndex<UEStruct>(Index));
	};

	DependencyManager::OnVisitCallbackType GenerateParamStructAssertionsCallback = [&AssertionStream, GenerateAssertionsForStruct](int32 ClassIndex) -> void
	{
		const StructWrapper Class = ObjectArray::GetByIndex<UEClass>(ClassIndex);

		const MemberManager Members = Class.GetMembers();

		for (const FunctionWrapper& Func : Members.IterateFunctions())
		{
			if (Func.GetFunctionFlags() & EFunctionFlags::Delegate)
				continue;

			if (!Func.IsPredefined() && Func.GetParamStructSize() > 0x0)
				GenerateAssertionsForStruct(AssertionStream, Func.AsStruct(), GetStructPrefixedName(Func.AsStruct()));
		}
	};

	for (PackageInfoHandle Package : PackageManager::IterateOverPackageInfos())
	{
		const std::string PackageName = Package.GetName();

		if (Package.HasStructs())
		{
			const DependencyManager& Structs = Package.GetSortedStructs();

			AssertionStream << fmt::format("\n#define {}_STRUCTS_{} \\\n", MD7::Globals::GSettings.Debug.AssertionMacroPrefix, PackageName);

			Structs.VisitAllNodesWithCallback(GenerateStructAssertionsCallback);
		}

		if (Package.HasClasses())
		{
			const DependencyManager& Classes = Package.GetSortedClasses();

			AssertionStream << fmt::format("\n#define {}_CLASSES_{} \\\n", MD7::Globals::GSettings.Debug.AssertionMacroPrefix, PackageName);
			Classes.VisitAllNodesWithCallback(GenerateStructAssertionsCallback);

			AssertionStream << fmt::format("\n#define {}_PARAMS_{} \\\n", MD7::Globals::GSettings.Debug.AssertionMacroPrefix, PackageName);
			Classes.VisitAllNodesWithCallback(GenerateParamStructAssertionsCallback);
		}
	}

	WriteFileEnd(AssertionStream, EFileType::DebugAssertions);
}

void CppGenerator::GenerateSDKHeader(StreamType& SdkHpp)
{
	WriteFileHead(SdkHpp, nullptr, EFileType::SdkHpp, "Includes the entire SDK. Include files directly for faster compilation!");


	auto ForEachElementCallback = [&SdkHpp](const PackageManagerIterationParams& OldParams, const PackageManagerIterationParams& NewParams, bool bIsStruct) -> void
	{
		PackageInfoHandle CurrentPackage = PackageManager::GetInfo(NewParams.RequiredPackage);

		const bool bHasClassesFile = CurrentPackage.HasClasses();
		const bool bHasStructsFile = (CurrentPackage.HasStructs() || CurrentPackage.HasEnums());

		if (bIsStruct && bHasStructsFile)
			SdkHpp << fmt::format("#include \"SDK/{}_structs.hpp\"\n", CurrentPackage.GetName());

		if (!bIsStruct && bHasClassesFile)
			SdkHpp << fmt::format("#include \"SDK/{}_classes.hpp\"\n", CurrentPackage.GetName());
	};

	PackageManager::IterateDependencies(ForEachElementCallback);

	if (!MD7::Globals::GSettings.CppGenerator.bIncludeParameterStructsInIDA)
	{
		// Causes param structs not to be included when importing the SDK, but still keeps them in SDK.hpp.
		SdkHpp << R"(
#ifdef IMPORT_CPP_SDK_INTO_IDA
	#define IMPORT_CPP_SDK_INTO_IDA_EXCLUDE_PARAMS
#endif // IMPORT_CPP_SDK_INTO_IDA
)";
	}

	// make available the parameter structs in IDA
	SdkHpp << "#if defined(IMPORT_CPP_SDK_INTO_IDA) && !defined(IMPORT_CPP_SDK_INTO_IDA_EXCLUDE_PARAMS)\n";

	auto ForEachElementCallbackForParams = [&SdkHpp](const PackageManagerIterationParams& OldParams, const PackageManagerIterationParams& NewParams, bool bIsStruct) -> void
	{
		PackageInfoHandle CurrentPackage = PackageManager::GetInfo(NewParams.RequiredPackage);

		const bool bHasParameterStructs = CurrentPackage.HasParameterStructs();
		if (!bIsStruct && bHasParameterStructs)
			SdkHpp << fmt::format("#include \"SDK/{}_parameters.hpp\"\n", CurrentPackage.GetName());
	};

	PackageManager::IterateDependencies(ForEachElementCallbackForParams);

	SdkHpp << "#endif // defined(IMPORT_CPP_SDK_INTO_IDA) && !defined(IMPORT_CPP_SDK_INTO_IDA_EXCLUDE_PARAMS)\n";

	WriteFileEnd(SdkHpp, EFileType::SdkHpp);
}

void CppGenerator::WriteFileHead(StreamType& File, PackageInfoHandle Package, EFileType Type, const std::string& CustomFileComment, const std::string& CustomIncludes)
{
	const auto& CppSettings = MD7::Globals::GSettings.CppGenerator;

	/* Write the utf8 BOM to indicate that this is a utf8 encoded file. */
	File << "\xEF\xBB\xBF";

	if (Type != EFileType::BasicCpp && Type != EFileType::Functions)
		File << "#pragma once\n";

	File << R"(
/*
* SDK generated by MobileDumper-7 & Dumper-7
*
* https://github.com/MJx0/MobileDumper-7
* https://github.com/Encryqed/Dumper-7
*/
)";

	if (Type == EFileType::SdkHpp)
		File << fmt::format("\n// {}\n// {}\n", InternalSettings::GameName, InternalSettings::GameVersion);


	File << fmt::format("\n// {}\n\n", Package.IsValidHandle() ? fmt::format("Package: {}", Package.GetName()) : CustomFileComment);

	/* The precompiled header needs to be the first include.*/
	if ((Type == EFileType::Functions || Type == EFileType::BasicCpp) && !MD7::Globals::GSettings.CppGenerator.PrecompiledHeaderFileName.empty())
	{
		File << fmt::format("#include <{}>\n\n", MD7::Globals::GSettings.CppGenerator.PrecompiledHeaderFileName);
	}

	if (!CustomIncludes.empty())
		File << CustomIncludes + "\n";

	if (Type != EFileType::BasicHpp && Type != EFileType::NameCollisionsInl && Type != EFileType::PropertyFixup && Type != EFileType::SdkHpp && Type != EFileType::DebugAssertions && Type != EFileType::UnrealContainers && Type != EFileType::UnicodeLib)
		File << "#include \"Basic.hpp\"\n";

	if (Type == EFileType::SdkHpp)
		File << "#include \"SDK/Basic.hpp\"\n";

	if (Type == EFileType::BasicHpp)
	{
		File << "#include \"../PropertyFixup.hpp\"\n";
		File << "#include \"../UnrealContainers.hpp\"\n";

		if (MD7::Globals::GSettings.Debug.bGenerateAssertionFile)
		{
			File << "#include \"../Assertions.inl\"\n";
		}

		if (!MD7::Globals::GSettings.CppGenerator.XORStringInclude.empty())
		{
			File << fmt::format("#include \"{}\"\n", MD7::Globals::GSettings.CppGenerator.XORStringInclude);
		}
	}

	if (Type == EFileType::BasicCpp)
	{
		File << "\n#include \"CoreUObject_classes.hpp\"";
		File << "\n#include \"CoreUObject_structs.hpp\"\n";
		File << "#include \"Engine_classes.hpp\"\n";

		if (const UEClass StringToNameOwner = GetStringToNameOwner())
		{
			const std::string OwnerPackage = PackageManager::GetName(StringToNameOwner.GetPackageIndex());

			if (OwnerPackage != "Engine" && OwnerPackage != "CoreUObject")
				File << fmt::format("#include \"{}_classes.hpp\"\n", OwnerPackage);
		}
	}

	if (Type == EFileType::Functions && (Package.HasClasses() || Package.HasParameterStructs()))
	{
		std::string PackageName = Package.GetName();

		File << "\n";

		if (Package.HasClasses())
			File << fmt::format("#include \"{}_classes.hpp\"\n", PackageName);

		if (Package.HasParameterStructs())
			File << fmt::format("#include \"{}_parameters.hpp\"\n", PackageName);

		File << "\n";
	}
	else if (Package.IsValidHandle())
	{
		File << "\n";

		const DependencyInfo& Dep                       = Package.GetPackageDependencies();
		const DependencyListType& CurrentDependencyList = Type == EFileType::Structs ? Dep.StructsDependencies : (Type == EFileType::Classes ? Dep.ClassesDependencies : Dep.ParametersDependencies);

		bool bAddNewLine = false;

		for (const auto& [PackageIndex, Requirements] : CurrentDependencyList)
		{
			bAddNewLine = true;

			std::string DependencyName = PackageManager::GetName(PackageIndex);

			if (Requirements.bShouldIncludeStructs)
				File << fmt::format("#include \"{}_structs.hpp\"\n", DependencyName);

			if (Requirements.bShouldIncludeClasses)
				File << fmt::format("#include \"{}_classes.hpp\"\n", DependencyName);
		}

		if (bAddNewLine)
			File << "\n";
	}

	if (Type == EFileType::SdkHpp || Type == EFileType::NameCollisionsInl || Type == EFileType::UnrealContainers || Type == EFileType::UnicodeLib)
		return; /* No namespace or packing in SDK.hpp or NameCollisions.inl */


	File << "\n";

	if constexpr (Utils::Memory::Is32Bit())
	{
		File << fmt::format("#pragma pack(push, 0x{:X})\n", Utils::Memory::k32BitStructPacking);
	}

	if (!MD7::Globals::GSettings.CppGenerator.SDKNamespaceName.empty())
	{
		File << "SDK_NAMESPACE_START\n";

		if (Type == EFileType::Parameters && !CppSettings.ParamNamespaceName.empty())
			File << "SDK_PARAM_NAMESPACE_START\n";
	}
	else if (!CppSettings.ParamNamespaceName.empty())
	{
		if (Type == EFileType::Parameters)
			File << "SDK_PARAM_NAMESPACE_START\n";
	}
}

void CppGenerator::WriteFileEnd(StreamType& File, EFileType Type)
{
	const auto& CppSettings = MD7::Globals::GSettings.CppGenerator;

	if (Type == EFileType::SdkHpp || Type == EFileType::NameCollisionsInl || Type == EFileType::UnrealContainers || Type == EFileType::UnicodeLib)
		return; /* No namespace or packing in SDK.hpp or NameCollisions.inl */

	if (!MD7::Globals::GSettings.CppGenerator.SDKNamespaceName.empty())
	{
		File << "\n";

		if (Type == EFileType::Parameters && !CppSettings.ParamNamespaceName.empty())
			File << "SDK_PARAM_NAMESPACE_END\n";

		File << "SDK_NAMESPACE_END\n";
	}
	else if (!CppSettings.ParamNamespaceName.empty())
	{
		if (Type == EFileType::Parameters)
			File << "\nSDK_PARAM_NAMESPACE_START\n";
	}

	if constexpr (Utils::Memory::Is32Bit())
	{
		File << "#pragma pack(pop)\n";
	}
}

void CppGenerator::GenerateTestSuit()
{
	const fs::path TestSuitFolder = MainFolder / "TestSuit";
	const fs::path SrcFolder      = TestSuitFolder / "src";

	std::error_code Ec;
	fs::create_directories(SrcFolder, Ec);

	const std::string& GameName = InternalSettings::GameName;

	// The SDK sources a core build compiles: the packages whose functions the TestSuit calls
	// (UObject lookups, UEngine::GetEngine, UWorld::GetWorld). Every header is included either way.
	const std::string& FilePrefix     = MD7::Globals::GSettings.CppGenerator.FilePrefix;
	const std::string CoreFunctions   = FilePrefix + PackageManager::GetName(ObjectArray::FindClassFast("Object").GetPackageIndex()) + "_functions.cpp";
	const std::string EngineFunctions = FilePrefix + PackageManager::GetName(ObjectArray::FindClassFast("Engine").GetPackageIndex()) + "_functions.cpp";

	/* Host.h - shared on both platforms. */
	{
		StreamType HostHeader(SrcFolder / "Host.h");
		HostHeader << R"HOSTH(#pragma once

// validation suite helpers.

#include <cstdint>
#include <functional>

namespace Host
{
	// True if Address is readable. Check before dereferencing anything from game memory.
	bool IsReadable(uintptr_t Address, size_t Size = 1);

	// Refreshes IsReadable's cache, if this platform has one. Call after the engine allocates more memory.
	void RefreshReadableRanges();

	// Runs Body, turning SIGSEGV/SIGBUS/SIGILL into a false return instead of a crash.
	bool RunGuarded(const std::function<void()>& Body);

	// Logs one line under MD7_LOG_TAG.
	void Log(const char* Format, ...) __attribute__((format(printf, 1, 2)));
} // namespace Host

// Runs the validation suite. Implemented in Validate.cpp, called from each platform's load hook.
void RunValidationSuite();
)HOSTH";
	}

	/* Validate.cpp - identical on both platforms; it only calls Host::* and SDK::*. */
	{
		StreamType ValidateFile(SrcFolder / "Validate.cpp");
		ValidateFile << R"VALIDATE(// Checks the generated SDK against the live game it was dumped from.
// Checks:
// GObjects/GNames resolve
// FNames decode correctly
// The class hierarchy walks
// ULevel::Actors and UDataTable::RowMap hold what they should
// ProcessEvent calls a native function

#include "Host.h"

#include <cctype>
#include <chrono>
#include <cinttypes>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "SDK.hpp"

namespace
{
	constexpr const char* kDivider = "────────────────────────────────────────────────────────────";

	int GChecks = 0;
	int GFailed = 0;

	// Logs one PASS/FAIL line, returns bCondition so a failed check can stop a walk early.
	bool Check(bool bCondition, const char* What, const char* FmtDetail = nullptr, ...)
	{
		GChecks++;

		char Detail[512] = {};

		if (FmtDetail)
		{
			va_list Args;
			va_start(Args, FmtDetail);
			std::vsnprintf(Detail, sizeof(Detail), FmtDetail, Args);
			va_end(Args);
		}

		if (!bCondition)
			GFailed++;

		Host::Log("  [%-4s]  %-46s %s", bCondition ? "PASS" : "FAIL", What, Detail);

		return bCondition;
	}

	// Prints a section header.
	void Section(const char* Title)
	{
		Host::Log("");
		Host::Log("┌── %s", Title);
	}

	// Prints an informational line under the current section - never counted as a check.
	void Info(const char* Format, ...) __attribute__((format(printf, 1, 2)));
	void Info(const char* Format, ...)
	{
		char Line[512] = {};

		va_list Args;
		va_start(Args, Format);
		std::vsnprintf(Line, sizeof(Line), Format, Args);
		va_end(Args);

		Host::Log("│   %s", Line);
	}

	// Trims to the part after the last '/', matching what FName::ToString returns.
	std::string TrimToLeafName(const std::string& Name)
	{
		const size_t Slash = Name.rfind('/');

		return Slash == std::string::npos ? Name : Name.substr(Slash + 1);
	}

	// A sane decoded name: non-empty, printable, not absurdly long.
	bool LooksLikeName(const std::string& Name)
	{
		if (Name.empty() || Name.size() > 0x400)
			return false;

		for (const char C : Name)
		{
			if (static_cast<unsigned char>(C) < 0x20)
				return false;
		}

		return true;
	}

	// Stricter than LooksLikeName: plain ASCII identifier characters only. FNamePool entries are
	// packed at a variable stride, so most raw indices land mid-entry rather than on a real one -
	// decoding one of those still produces "printable" bytes, just not a real name. Used only to
	// pick entries worth showing in the first-N names printout, not for any correctness check.
	bool LooksLikeIdentifier(const std::string& Name)
	{
		if (Name.empty() || Name.size() > 128)
			return false;

		for (const char C : Name)
		{
			const unsigned char Uc = static_cast<unsigned char>(C);

			if (Uc >= 0x80 || !(std::isalnum(Uc) || Uc == '_'))
				return false;
		}

		return true;
	}

	// True if Object, and its Class, can be read as a full UObject.
	bool IsPlausibleObject(const SDK::UObject* Object)
	{
		if (!Host::IsReadable(reinterpret_cast<uintptr_t>(Object), sizeof(SDK::UObject)))
			return false;

		return Host::IsReadable(reinterpret_cast<uintptr_t>(Object->GetClass()), sizeof(SDK::UObject));
	}

	// True if Struct can be read far enough to reach SuperStruct.
	bool IsPlausibleStruct(const SDK::UStruct* Struct)
	{
		return Host::IsReadable(reinterpret_cast<uintptr_t>(Struct), sizeof(SDK::UStruct));
	}

	// ---------------------------------------------------------------- the checks

	void CheckModuleAndOffsets()
	{
		Section("Module & Offsets");

		const uintptr_t Base = SDK::InSDKUtils::GetImageBase();

		Check(Base != 0, "GetImageBase() resolves", "base=0x%" PRIxPTR, Base);
		Info("Module Name: \"%s\"", SDK::EngineInfo::UnrealModuleName);

		Check(SDK::Offsets::GObjects != 0, "Offsets::GObjects is set", "0x%llX", (unsigned long long)SDK::Offsets::GObjects);
		Check(SDK::Offsets::GNames != 0, "Offsets::GNames is set", "0x%llX", (unsigned long long)SDK::Offsets::GNames);

		// Offsets are module-relative, so they must land inside the module's own mapping.
		Check(Host::IsReadable(Base + SDK::Offsets::GObjects, sizeof(void*)), "GObjects address is mapped", "0x%" PRIxPTR, Base + SDK::Offsets::GObjects);
		Check(Host::IsReadable(Base + SDK::Offsets::GNames, sizeof(void*)), "GNames address is mapped", "0x%" PRIxPTR, Base + SDK::Offsets::GNames);

		Info("Engine Info: %s (%d.%d.%d), TCharSize=%d",
		     SDK::EngineInfo::EngineVersion,
		     SDK::EngineInfo::EngineMajor,
		     SDK::EngineInfo::EngineMinor,
		     SDK::EngineInfo::EnginePatch,
		     SDK::EngineInfo::TCharSize);

		Check(SDK::EngineInfo::EngineMajor >= 4 && SDK::EngineInfo::EngineMajor <= 6, "EngineInfo major is 4 to 6", "%d", SDK::EngineInfo::EngineMajor);
		Check(SDK::EngineInfo::TCharSize == 2 || SDK::EngineInfo::TCharSize == 4, "EngineInfo TCharSize is 2 or 4", "%d", SDK::EngineInfo::TCharSize);
	}

	void CheckObjectArray(int32_t& OutNum)
	{
		Section("GObjects");

		OutNum = 0;

		SDK::TUObjectArray* Objects = SDK::InSDKUtils::GetGObjects();

		if (!Check(Host::IsReadable(reinterpret_cast<uintptr_t>(Objects), sizeof(SDK::TUObjectArray)), "GetGObjects() is mapped", "0x%" PRIxPTR, reinterpret_cast<uintptr_t>(Objects)))
			return;

		const int32_t Num = Objects->Num();
		OutNum            = Num;

		// A loaded game has thousands of objects; far fewer or far more means the wrong address.
		Check(Num > 1000 && Num < 20'000'000, "Num() is plausible", "%d objects", Num);
	}

	void CheckObjectIteration(int32_t Num, std::vector<SDK::UObject*>& OutSample)
	{
		Section("Object Iteration");

		if (Num <= 0)
		{
			Check(false, "Iteration skipped", "No object count");
			return;
		}

		int32_t Resolved    = 0;
		int32_t Named       = 0;
		int32_t Faulted     = 0;
		const int32_t Limit = Num < 2000 ? Num : 2000;

		for (int32_t i = 0; i < Limit; i++)
		{
			// Guarded per index: one corrupt object shouldn't take the whole scan down with it.
			const bool bOk = Host::RunGuarded([&]
			{
				SDK::UObject* Object = SDK::InSDKUtils::GetObjectByIndex(i);

				if (!IsPlausibleObject(Object))
					return;

				Resolved++;

				const std::string Name = Object->GetName();

				if (LooksLikeName(Name))
				{
					Named++;

					if (OutSample.size() < 10)
						OutSample.push_back(Object);
				}
			});

			if (!bOk)
				Faulted++;
		}

		// Index gaps are normal, but most low-index slots should still be live.
		Check(Resolved > Limit / 2, "Most low indices resolve", "%d/%d", Resolved, Limit);
		Check(Named > 0 && Named >= Resolved - (Resolved / 10), "Resolved objects have sane names", "%d/%d printable", Named, Resolved);

		if (Faulted > 0)
			Info("%d/%d indices faulted on access and were skipped", Faulted, Limit);

		Check(SDK::InSDKUtils::GetObjectByIndex(-1) == nullptr, "GetObjectByIndex(-1) is null");
		Check(SDK::InSDKUtils::GetObjectByIndex(Num + 1000) == nullptr, "GetObjectByIndex(out of range) is null");

		for (SDK::UObject* Object : OutSample)
			Info("[%02d] %s", Object->GetIndex(), Object->GetFullName().c_str());
	}

	void CheckNames(const std::vector<SDK::UObject*>& Sample)
	{
		Section("FNames");

		const uintptr_t Names = SDK::InSDKUtils::GetGNames();

		Check(Host::IsReadable(Names, sizeof(void*)), "GetGNames() is mapped", "0x%" PRIxPTR, Names);

		// Index 0 is always "None", in every engine version. Guarded like every other read here.
		std::string Zero;
		Host::RunGuarded([&] { Zero = SDK::InSDKUtils::GetNameByIndex(0); });
		Check(Zero == "None", "GetNameByIndex(0) == \"None\"", "got \"%s\"", Zero.c_str());

		Check(SDK::InSDKUtils::GetNameByIndex(-1).empty(), "GetNameByIndex(-1) is empty");

		// Not just indices 0-9: most raw indices land mid-entry (see LooksLikeIdentifier), so
		// this scans ahead for the first 10 that actually decode to a real name. Guarded per
		// index: a single corrupt entry shouldn't take down the whole scan.
		int32_t NameScanFaults = 0;

		for (int32_t i = 0, Shown = 0; i < 500 && Shown < 10; i++)
		{
			std::string Entry;
			const bool bOk = Host::RunGuarded([&] { Entry = SDK::InSDKUtils::GetNameByIndex(i); });

			if (!bOk)
			{
				NameScanFaults++;
				continue;
			}

			if (LooksLikeIdentifier(Entry))
			{
				Info("[%02d] %s", i, Entry.c_str());
				Shown++;
			}
		}

		if (NameScanFaults > 0)
			Info("%d indices faulted on access while scanning for names and were skipped", NameScanFaults);

		// A name read via FName must match the same name read straight from the pool.
		int32_t Agree    = 0;
		int32_t Compared = 0;
		int32_t Faulted  = 0;

		for (SDK::UObject* Object : Sample)
		{
			Compared++;

			std::string ViaObject, ViaIndex;
			const bool bOk = Host::RunGuarded([&]
			{
				ViaObject = Object->GetName();
				ViaIndex  = TrimToLeafName(SDK::InSDKUtils::GetNameByIndex(Object->Name.GetComparisonIndex()));
			});

			if (!bOk)
			{
				Faulted++;
				continue;
			}

			if (!ViaIndex.empty() && ViaIndex == ViaObject)
				Agree++;
			else
				Info("Mismatch: Object \"%s\" vs Index %d -> \"%s\"", ViaObject.c_str(), Object->Name.GetComparisonIndex(), ViaIndex.c_str());
		}

		if (Faulted > 0)
			Info("%d/%d sample objects faulted on access and were skipped", Faulted, Compared);

		Check(Compared > Faulted && Agree == Compared - Faulted, "Objects FName and GNames agree on names", "%d/%d", Agree, Compared - Faulted);
	}

	void CheckClassesAndHierarchy()
	{
		Section("Classes & Hierarchy");

		// Exists in every UE game; finding them exercises name lookup and StaticClass caching.
		const char* const Required[] = {"Object", "Class", "Field", "Struct", "Function", "Actor", "Pawn", "PlayerController", "World"};

		int32_t Found = 0;

		for (const char* Name : Required)
		{
			// FindClassFast takes a leaf name, not a full path.
			SDK::UClass* Class = SDK::UObject::FindClassFast(std::string(Name));

			if (IsPlausibleStruct(Class))
			{
				Found++;
				continue;
			}

			Info("Missing class: %s", Name);
		}

		Check(Found == static_cast<int32_t>(sizeof(Required) / sizeof(Required[0])), "Core classes are findable", "%d/%zu", Found, sizeof(Required) / sizeof(Required[0]));

		SDK::UClass* ActorClass  = SDK::UObject::FindClassFast("Actor");
		SDK::UClass* ObjectClass = SDK::UObject::FindClassFast("Object");

		if (!IsPlausibleStruct(ActorClass) || !IsPlausibleStruct(ObjectClass))
		{
			Check(false, "hierarchy walk skipped", "Actor or Object class missing");
			return;
		}

		// StaticClass() must land on the same object as the by-name lookup.
		Check(SDK::AActor::StaticClass() == ActorClass, "AActor::StaticClass() matches FindClass(\"Actor\")");
		Check(SDK::UObject::StaticClass() == ObjectClass, "UObject::StaticClass() matches FindClass(\"Object\")");

		// Walking Super from Actor must terminate at Object.
		int32_t Depth         = 0;
		SDK::UStruct* Current = ActorClass;
		bool bReachedObject   = false;

		while (IsPlausibleStruct(Current) && Depth < 32)
		{
			if (Current == ObjectClass)
			{
				bReachedObject = true;
				break;
			}

			Current = Current->GetSuperStruct();
			Depth++;
		}

		Check(bReachedObject, "Actor's Super chain reaches Object", "depth %d", Depth);

		// IsA uses cast flags, a separate mechanism from the chain walk above.
		Check(ActorClass->IsA(SDK::EClassCastFlags::Class), "Actor's class object IsA Class");
		Check(!ActorClass->IsA(SDK::EClassCastFlags::Enum), "Actor's class object is not an Enum");
	}

	void CheckOuterChain(const std::vector<SDK::UObject*>& Sample)
	{
		Section("Outer Chains");

		if (Sample.empty())
		{
			Check(false, "Outer walk skipped", "No sample objects");
			return;
		}

		int32_t Terminated = 0;

		for (SDK::UObject* Object : Sample)
		{
			SDK::UObject* Current = Object;
			int32_t Depth         = 0;

			// Every chain should end at a package with a null Outer.
			while (Depth < 32)
			{
				SDK::UObject* Outer = Current->GetOuter();

				if (!Outer)
				{
					Terminated++;
					break;
				}

				if (!IsPlausibleObject(Outer))
					break;

				Current = Outer;
				Depth++;
			}
		}

		Check(Terminated == static_cast<int32_t>(Sample.size()), "Every Outer chain terminates", "%d/%zu", Terminated, Sample.size());
	}

	// GEngine/GWorld aren't required - a game may legitimately not expose them.
	void CheckEngineGlobal(const char* Label, uintptr_t Offset, uintptr_t (*Decrypt)(uintptr_t), const char* ClassName)
	{
		if (Offset == 0)
		{
			Info("Offsets::%s not found by the dumper, skipping", Label);
			return;
		}

		const uintptr_t Slot = SDK::InSDKUtils::GetImageBase() + Offset;

		if (!Host::IsReadable(Slot, sizeof(void*)))
		{
			Info("%s slot 0x%" PRIxPTR " not mapped, skipping", Label, Slot);
			return;
		}

		// Typed as UObject*: not every dump has the reflected class, and identity is all we need.
		SDK::UObject* Instance = reinterpret_cast<SDK::UObject*>(Decrypt(*reinterpret_cast<uintptr_t*>(Slot)));

		if (!IsPlausibleObject(Instance))
		{
			Info("%s is null or not a live object (normal before a level loads)", Label);
			return;
		}

		Info("%s -> %s", Label, Instance->GetFullName().c_str());

		SDK::UClass* Class = SDK::UObject::FindClassFast(ClassName);

		if (!IsPlausibleStruct(Class))
			return;

		char What[64] = {};
		std::snprintf(What, sizeof(What), "%s IsA %s", Label, ClassName);

		Check(Instance->IsA(Class), What);
	}

	void CheckEngineGlobals()
	{
		Section("Engine Globals");

		CheckEngineGlobal("GEngine", SDK::Offsets::GEngine, &SDK::DecryptionUtils::DecryptGEngine, "Engine");
		CheckEngineGlobal("GWorld", SDK::Offsets::GWorld, &SDK::DecryptionUtils::DecryptGWorld, "World");
	}

	// The SDK accessors work without the static offsets (GObjects scan, GameViewport->World), so test them directly.
	void CheckEngineAccessors()
	{
		Section("Engine Accessors");

		SDK::UEngine* Engine = SDK::UEngine::GetEngine();

		Check(IsPlausibleObject(Engine), "UEngine::GetEngine() returns a live object", "0x%" PRIxPTR, reinterpret_cast<uintptr_t>(Engine));

		if (!IsPlausibleObject(Engine))
			return;

		Info("GetEngine() -> %s", Engine->GetFullName().c_str());
		Check(Engine->IsA(SDK::UEngine::StaticClass()) && !Engine->IsDefaultObject(), "GetEngine() is an Engine instance, not the CDO");

		// GetEngine() only scans GObjects when Offsets::GEngine is 0; run that fallback here so it is tested either way.
		SDK::UEngine* Scanned = nullptr;

		for (int32_t i = 0; i < SDK::InSDKUtils::GetGObjects()->Num() && !Scanned; i++)
		{
			SDK::UObject* Obj = SDK::InSDKUtils::GetObjectByIndex(i);

			if (IsPlausibleObject(Obj) && Obj->IsA(SDK::UEngine::StaticClass()) && !Obj->IsDefaultObject())
				Scanned = static_cast<SDK::UEngine*>(Obj);
		}

		Check(Scanned == Engine, "GObjects-scan fallback finds the same Engine", "0x%" PRIxPTR " vs 0x%" PRIxPTR,
		      reinterpret_cast<uintptr_t>(Scanned), reinterpret_cast<uintptr_t>(Engine));

		SDK::UWorld* World = SDK::UWorld::GetWorld();

		if (!IsPlausibleObject(World))
		{
			Info("UWorld::GetWorld() is null (no world loaded yet), skipping world checks");
			return;
		}

		Info("GetWorld() -> %s", World->GetFullName().c_str());
		Check(World->IsA(SDK::UWorld::StaticClass()), "UWorld::GetWorld() IsA World");

		SDK::UGameViewportClient* Viewport = Engine->GameViewport;

		if (!IsPlausibleObject(Viewport))
		{
			Info("GEngine->GameViewport is null, skipping viewport check");
			return;
		}

		// The GetWorld() fallback when Offsets::GWorld is 0.
		Check(Viewport->World == World, "GameViewport->World fallback matches GetWorld()", "0x%" PRIxPTR " vs 0x%" PRIxPTR,
		      reinterpret_cast<uintptr_t>(Viewport->World), reinterpret_cast<uintptr_t>(World));
	}

	// NumParams and ParamSize are only in the SDK when the dumper found them.
	template<typename FunctionType>
	void CheckFunctionParams(FunctionType* Func, int32_t ExpectedParams, int32_t ExpectedSize)
	{
		if constexpr (requires(FunctionType* F) { F->GetNumParams(); })
			Check(Func->GetNumParams() == ExpectedParams, "UFunction::NumParams counts the parameters", "%d", static_cast<int32_t>(Func->GetNumParams()));

		if constexpr (requires(FunctionType* F) { F->GetParamSize(); })
			Check(Func->GetParamSize() == ExpectedSize, "UFunction::ParamSize is the parameters' size", "0x%X", static_cast<int32_t>(Func->GetParamSize()));
	}

	// Each class's interface list reads as an array of interface classes.
	template<typename ClassType>
	void CheckImplementedInterfaces()
	{
		Section("Implemented Interfaces");

		if constexpr (!requires(ClassType* Class) { Class->GetImplementedInterfaces(); })
		{
			Info("UClass::ImplementedInterfaces was not found by the dumper, skipping");
		}
		else
		{
			constexpr int32_t kMaxClasses = 256;
			constexpr int32_t kMaxEntries = 1024;

			SDK::TUObjectArray* Objects = SDK::InSDKUtils::GetGObjects();
			const int32_t Num           = Objects->Num();

			int32_t Classes   = 0;
			int32_t BadArrays = 0;
			int32_t Entries   = 0;
			int32_t Good      = 0;

			for (int32_t i = 0; i < Num && Classes < kMaxClasses; i++)
			{
				SDK::UObject* Obj = SDK::InSDKUtils::GetObjectByIndex(i);

				if (!IsPlausibleObject(Obj) || Obj->IsDefaultObject() || !Obj->IsA(ClassType::StaticClass()))
					continue;

				auto Interfaces     = static_cast<ClassType*>(Obj)->GetImplementedInterfaces();
				const int32_t Count = Interfaces.Num();

				if (Count == 0)
					continue;

				Classes++;

				if (Count < 0 || Count > kMaxEntries || Interfaces.Max() < Count
				    || !Host::IsReadable(reinterpret_cast<uintptr_t>(Interfaces.GetDataPtr()), Count * sizeof(*Interfaces.GetDataPtr())))
				{
					BadArrays++;
					continue;
				}

				for (int32_t j = 0; j < Count; j++)
				{
					Entries++;

					SDK::UClass* Interface = Interfaces.GetDataPtr()[j].Class;

					if (IsPlausibleStruct(Interface) && Interface->IsSubclassOf(SDK::IInterface::StaticClass()))
						Good++;
				}
			}

			if (Classes == 0)
			{
				Info("No class implements an interface yet, skipping");
				return;
			}

			Check(BadArrays == 0, "UClass::ImplementedInterfaces reads as an array", "%d class(es)", Classes);
			Check(Entries > 0 && Good == Entries, "Implemented interfaces are interface classes", "%d/%d", Good, Entries);
		}
	}

	// Calls a pure native function through ProcessEvent: a wrong vtable index faults or returns something else.
	void CheckProcessEvent()
	{
		Section("ProcessEvent");

		SDK::UClass* MathLibrary = SDK::UObject::FindClassFast("KismetMathLibrary");
		SDK::UFunction* AddIntInt = SDK::UObject::FindObjectFast<SDK::UFunction>("Add_IntInt", SDK::EClassCastFlags::Function);

		if (!IsPlausibleStruct(MathLibrary) || !IsPlausibleStruct(AddIntInt) || AddIntInt->GetOuter() != MathLibrary)
		{
			Info("KismetMathLibrary.Add_IntInt not found, skipping the ProcessEvent call");
			return;
		}

		// The layout is fixed, so the call needs no reflection.
		struct FAddIntIntParms { int32_t A; int32_t B; int32_t ReturnValue; };

		if (!Check(AddIntInt->GetSize() == static_cast<int32_t>(sizeof(FAddIntIntParms)), "Add_IntInt takes (int32, int32) -> int32", "ParmsSize=%d", AddIntInt->GetSize()))
			return;

		CheckFunctionParams(AddIntInt, 3, static_cast<int32_t>(sizeof(FAddIntIntParms)));

		SDK::UObject* Cdo = MathLibrary->GetClassDefaultObject();

		if (!Check(IsPlausibleObject(Cdo), "KismetMathLibrary has a default object", "0x%" PRIxPTR, reinterpret_cast<uintptr_t>(Cdo)))
			return;

		void** VTable = static_cast<void**>(Cdo->VTable);

		if (!Check(Host::IsReadable(reinterpret_cast<uintptr_t>(VTable + SDK::Offsets::ProcessEventIdx), sizeof(void*)),
		           "ProcessEvent vtable slot is mapped", "Index=%d", SDK::Offsets::ProcessEventIdx))
			return;

		const uintptr_t Target = reinterpret_cast<uintptr_t>(VTable[SDK::Offsets::ProcessEventIdx]);
		Info("ProcessEvent: Index=%d -> 0x%" PRIxPTR " (module +0x%" PRIxPTR ")", SDK::Offsets::ProcessEventIdx, Target, Target - SDK::InSDKUtils::GetImageBase());

		// Past the vtable's end the slot may hold data rather than code; fail cleanly instead of jumping there.
		if (!Check(Host::IsReadable(Target, sizeof(uint32_t)), "ProcessEvent vtable slot points to mapped memory", "0x%" PRIxPTR, Target))
			return;

		FAddIntIntParms Parms{ 19, 23, 0 };
		Cdo->ProcessEvent(AddIntInt, &Parms);

		if (!Check(Parms.ReturnValue == 42, "ProcessEvent runs Add_IntInt(19, 23)", "returned %d", Parms.ReturnValue))
			return;

		Parms = { -1000, 7, 0 };
		Cdo->ProcessEvent(AddIntInt, &Parms);

		Check(Parms.ReturnValue == -993, "ProcessEvent runs Add_IntInt(-1000, 7)", "returned %d", Parms.ReturnValue);
	}

	// ULevel::Actors is not reflected, so it is checked from both sides: its entries are actors of that level,
	// and the live actors of a level are listed in it.
	template<typename LevelType>
	void CheckLevelActors()
	{
		Section("Level Actors");

		if constexpr (!requires(LevelType* Level) { Level->Actors; })
		{
			Info("ULevel::Actors was not found by the dumper, skipping");
		}
		else
		{
			constexpr int32_t kMaxLevels  = 8;
			constexpr int32_t kMaxEntries = 1 << 20;

			SDK::TUObjectArray* Objects = SDK::InSDKUtils::GetGObjects();
			const int32_t Num           = Objects->Num();

			std::unordered_map<SDK::UObject*, std::unordered_set<SDK::UObject*>> Listed;
			int32_t Levels       = 0;
			int32_t BadArrays    = 0;
			int32_t Entries      = 0;
			int32_t EntriesOwned = 0;

			for (int32_t i = 0; i < Num && Levels < kMaxLevels; i++)
			{
				SDK::UObject* Obj = SDK::InSDKUtils::GetObjectByIndex(i);

				if (!IsPlausibleObject(Obj) || Obj->IsDefaultObject() || !Obj->IsA(LevelType::StaticClass()))
					continue;

				Levels++;

				const auto& Actors = static_cast<LevelType*>(Obj)->Actors;
				const int32_t Count = Actors.Num();

				if (Count < 0 || Count > kMaxEntries || Actors.Max() < Count
				    || (Count > 0 && !Host::IsReadable(reinterpret_cast<uintptr_t>(Actors.GetDataPtr()), Count * sizeof(void*))))
				{
					BadArrays++;
					continue;
				}

				std::unordered_set<SDK::UObject*>& Set = Listed[Obj];

				for (int32_t j = 0; j < Count; j++)
				{
					SDK::UObject* Actor = Actors.GetDataPtr()[j];
					if (!Actor)
						continue;

					Set.insert(Actor);
					Entries++;

					if (IsPlausibleObject(Actor) && Actor->IsA(SDK::AActor::StaticClass()) && Actor->GetOuter() == Obj)
						EntriesOwned++;
				}
			}

			if (Levels == 0)
			{
				Info("No level is loaded yet, skipping");
				return;
			}

			Check(BadArrays == 0, "ULevel::Actors reads as an array in every level", "%d level(s)", Levels);

			if (Entries > 0)
				Check(EntriesOwned * 100 >= Entries * 95, "ULevel::Actors entries are actors of their level", "%d/%d", EntriesOwned, Entries);

			// Destroyed actors leave the array before GC frees them, hence the tolerance.
			int32_t Owned  = 0;
			int32_t InList = 0;

			for (int32_t i = 0; i < Num; i++)
			{
				SDK::UObject* Obj = SDK::InSDKUtils::GetObjectByIndex(i);

				if (!IsPlausibleObject(Obj) || Obj->IsDefaultObject() || !Obj->IsA(SDK::AActor::StaticClass()))
					continue;

				const auto It = Listed.find(Obj->GetOuter());
				if (It == Listed.end())
					continue;

				Owned++;

				if (It->second.contains(Obj))
					InList++;
			}

			if (Owned == 0)
			{
				Info("No live actor belongs to the sampled levels, skipping");
				return;
			}

			Check(InList * 100 >= Owned * 90, "Live actors are listed in their level's Actors", "%d/%d", InList, Owned);
		}
	}

	// Visits every element of a TMap or TCompactMap; false if its header is not a plausible map.
	template<typename MapType, typename FuncType>
	bool ForEachMapPair(const MapType& Map, FuncType&& Body)
	{
		constexpr int32_t kMaxElements = 1 << 20;

		if constexpr (requires { Map.NumAllocated(); })
		{
			if (Map.Num() < 0 || Map.NumAllocated() < Map.Num() || Map.Max() < Map.NumAllocated() || Map.Max() > kMaxElements)
				return false;

			for (int32_t i = 0; i < Map.NumAllocated(); i++)
			{
				if (Map.IsValidIndex(i))
					Body(Map[i]);
			}
		}
		else
		{
			if (Map.Num() < 0 || Map.Max() < Map.Num() || Map.Max() > kMaxElements)
				return false;

			if (Map.Num() > 0 && !Host::IsReadable(reinterpret_cast<uintptr_t>(Map.GetDataPtr()), Map.Num() * sizeof(*Map.GetDataPtr())))
				return false;

			for (int32_t i = 0; i < Map.Num(); i++)
				Body(Map[i]);
		}

		return true;
	}

	// UDataTable::RowMap is not reflected; at a wrong offset its keys stop being names and its rows stop being readable.
	template<typename TableType>
	void CheckDataTables()
	{
		Section("Data Tables");

		if constexpr (!requires(TableType* Table) { Table->RowMap; Table->RowStruct; })
		{
			Info("UDataTable::RowMap or RowStruct is missing, skipping");
		}
		else
		{
			constexpr int32_t kMaxTables = 64;

			SDK::TUObjectArray* Objects = SDK::InSDKUtils::GetGObjects();
			const int32_t Num           = Objects->Num();

			// Rows are filled while a table serializes, so a table that is still loading may be half built.
			constexpr SDK::EObjectFlags kLoadingFlags = SDK::EObjectFlags::NeedLoad | SDK::EObjectFlags::NeedPostLoad | SDK::EObjectFlags::WillBeLoaded;

			// The game may empty and refill a loaded table while it is read, leaving freed rows in it for a moment.
			constexpr int32_t kMaxResamples = 3;

			int32_t Tables    = 0;
			int32_t Loading   = 0;
			int32_t Resampled = 0;
			int32_t BadMaps   = 0;
			int32_t Rows      = 0;
			int32_t GoodRows  = 0;

			for (int32_t i = 0; i < Num && Tables < kMaxTables; i++)
			{
				SDK::UObject* Obj = SDK::InSDKUtils::GetObjectByIndex(i);

				if (!IsPlausibleObject(Obj) || Obj->IsDefaultObject() || !Obj->IsA(TableType::StaticClass()))
					continue;

				if (Obj->GetFlags() & kLoadingFlags)
				{
					Loading++;
					continue;
				}

				TableType* Table = static_cast<TableType*>(Obj);

				SDK::UStruct* RowStruct = Table->RowStruct;
				if (!IsPlausibleStruct(RowStruct))
					continue;

				const int32_t RowSize = RowStruct->GetSize();
				Tables++;

				int32_t TableRows = 0;
				int32_t TableGood = 0;
				bool bIsMap       = false;

				for (int32_t Attempt = 0; Attempt <= kMaxResamples; Attempt++)
				{
					if (Attempt > 0)
					{
						if (Attempt == 1)
							Resampled++;

						std::this_thread::sleep_for(std::chrono::seconds(1));
					}

					TableRows = 0;
					TableGood = 0;

					bIsMap = ForEachMapPair(Table->RowMap, [&](const auto& Pair)
					{
						TableRows++;

						const std::string Name = Pair.Key().ToString();
						const uintptr_t Row    = reinterpret_cast<uintptr_t>(Pair.Value());

						if (LooksLikeName(Name) && Name != "None" && Row && Host::IsReadable(Row, RowSize > 0 ? RowSize : 1))
							TableGood++;
					});

					if (bIsMap && TableGood == TableRows)
						break;
				}

				Rows     += TableRows;
				GoodRows += TableGood;

				if (!bIsMap)
					BadMaps++;
			}

			if (Loading > 0)
				Info("%d data table(s) still loading, not sampled", Loading);

			if (Resampled > 0)
				Info("%d data table(s) had bad rows on first read and were read again", Resampled);

			if (Tables == 0)
			{
				Info("No data table is loaded yet, skipping");
				return;
			}

			Check(BadMaps == 0, "UDataTable::RowMap reads as a map in every table", "%d table(s)", Tables);

			if (Rows == 0)
			{
				Info("Every sampled data table is empty, skipping the row check");
				return;
			}

			Check(GoodRows == Rows, "Data table rows have a name and readable data", "%d/%d row(s)", GoodRows, Rows);
		}
	}

	// Runs one check group under RunGuarded, so a fault is a failure instead of a crash.
	void RunGroup(const char* What, const std::function<void()>& Body)
	{
		if (Host::RunGuarded(Body))
			return;

		GChecks++;
		GFailed++;
		Host::Log("  [FAIL]  %-46s Faulted - See the last line above for how far it got", What);
	}

	// Seconds from load to the first check. Injected at launch, the TestSuit is up long before the
	// game has loaded a level or its data tables; time spent waiting for the engine counts toward it.
)VALIDATE" << fmt::format("#ifndef MD7_START_DELAY\n#define MD7_START_DELAY {}\n#endif\n", MD7::Globals::GSettings.CppGenerator.TestSuitStartDelay) << R"VALIDATE(

	// Waits for the module to load and GObjects to populate, polling rather than one fixed sleep.
	bool WaitForEngine(int32_t TimeoutSeconds)
	{
		for (int32_t Elapsed = 0; Elapsed < TimeoutSeconds; Elapsed += 2)
		{
			Host::RefreshReadableRanges();

			if (SDK::InSDKUtils::GetImageBase())
			{
				SDK::TUObjectArray* Objects = SDK::InSDKUtils::GetGObjects();

				if (Host::IsReadable(reinterpret_cast<uintptr_t>(Objects), sizeof(SDK::TUObjectArray)) && Objects->Num() > 1000)
					return true;
			}

			if (Elapsed == 0)
				Host::Log("Waiting up to %ds for the engine module and GObjects", TimeoutSeconds);

			std::this_thread::sleep_for(std::chrono::seconds(2));
		}

		return false;
	}

	void RunSuite()
	{
		const auto StartTime = std::chrono::steady_clock::now();

		Host::Log("%s", kDivider);
		Host::Log("  SDK VALIDATION — %s", MD7_TARGET_PACKAGE);
		Host::Log("%s", kDivider);

		if (!WaitForEngine(180))
		{
			Host::Log("");
			Host::Log("Engine did not become ready within 180s (module=0x%" PRIxPTR ") - nothing to validate.",
			          SDK::InSDKUtils::GetImageBase());
			return;
		}

		// A freshly launched game has objects before it has an engine; give it time so the engine checks run.
		if (!IsPlausibleObject(SDK::UEngine::GetEngine()))
		{
			Host::Log("Waiting up to 60s for the engine object");

			for (int32_t Elapsed = 0; Elapsed < 60 && !IsPlausibleObject(SDK::UEngine::GetEngine()); Elapsed += 2)
			{
				std::this_thread::sleep_for(std::chrono::seconds(2));
				Host::RefreshReadableRanges();
			}

			if (!IsPlausibleObject(SDK::UEngine::GetEngine()))
				Host::Log("No engine object after 60s, running the checks without it");
		}

		const auto ChecksStart = StartTime + std::chrono::seconds(MD7_START_DELAY);
		if (std::chrono::steady_clock::now() < ChecksStart)
		{
			Host::Log("Waiting %llds for the game to finish loading", static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(ChecksStart - std::chrono::steady_clock::now()).count()));
			std::this_thread::sleep_until(ChecksStart);
		}

		Host::RefreshReadableRanges();

		int32_t Num = 0;
		std::vector<SDK::UObject*> Sample;

		RunGroup("Module & Offsets", [&] { CheckModuleAndOffsets(); });
		RunGroup("GObjects", [&] { CheckObjectArray(Num); });
		RunGroup("Object Iteration", [&] { CheckObjectIteration(Num, Sample); });
		RunGroup("FNames", [&] { CheckNames(Sample); });
		RunGroup("Classes & Hierarchy", [&] { CheckClassesAndHierarchy(); });
		RunGroup("Implemented Interfaces", [&] { CheckImplementedInterfaces<SDK::UClass>(); });
		RunGroup("Outer Chains", [&] { CheckOuterChain(Sample); });
		RunGroup("Engine Globals", [&] { CheckEngineGlobals(); });
		RunGroup("Engine Accessors", [&] { CheckEngineAccessors(); });
		RunGroup("Level Actors", [&] { CheckLevelActors<SDK::ULevel>(); });
		RunGroup("Data Tables", [&] { CheckDataTables<SDK::UDataTable>(); });
		RunGroup("ProcessEvent", [&] { CheckProcessEvent(); });

		Host::Log("");
		Host::Log("%s", kDivider);

		if (GFailed == 0)
			Host::Log("  ALL %d CHECKS PASSED", GChecks);
		else
			Host::Log("  %d OF %d CHECKS FAILED", GFailed, GChecks);

		Host::Log("%s", kDivider);
	}
} // namespace

void RunValidationSuite()
{
	RunSuite();
}
)VALIDATE";
	}

	/* CMakeLists.txt - shared, branches ANDROID / iOS exactly like this repo's own root CMakeLists.txt. */
	{
		StreamType CMakeFile(TestSuitFolder / "CMakeLists.txt");
		CMakeFile << fmt::format(R"CMAKE(cmake_minimum_required(VERSION 3.22)

project(MD7TestSuit LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(MD7_SDK_DIR "${{CMAKE_CURRENT_LIST_DIR}}/..")

if(NOT EXISTS "${{MD7_SDK_DIR}}/SDK/Basic.cpp")
	message(FATAL_ERROR "No generated SDK found next to TestSuit/ at ${{MD7_SDK_DIR}}")
endif()

if(ANDROID)
	set(MD7_PLATFORM_SRC "${{CMAKE_CURRENT_LIST_DIR}}/src/Host.cpp")
elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
	enable_language(OBJCXX)
	set(MD7_PLATFORM_SRC "${{CMAKE_CURRENT_LIST_DIR}}/src/Host.mm")
else()
	message(FATAL_ERROR "TestSuit only builds for Android or iOS. Set -DCMAKE_SYSTEM_NAME=Android or iOS.")
endif()

# core compiles only the SDK sources the TestSuit calls into. Validate.cpp includes every header and
# Assertions.inl, so every layout assertion is checked either way.
set(MD7_SDK_BUILD "full" CACHE STRING "SDK sources to compile: full or core")
set_property(CACHE MD7_SDK_BUILD PROPERTY STRINGS full core)

if(MD7_SDK_BUILD STREQUAL "core")
	set(MD7_SDK_SOURCES "")
	foreach(MD7_SDK_FILE Basic.cpp {2} {3})
		if(EXISTS "${{MD7_SDK_DIR}}/SDK/${{MD7_SDK_FILE}}")
			list(APPEND MD7_SDK_SOURCES "${{MD7_SDK_DIR}}/SDK/${{MD7_SDK_FILE}}")
		endif()
	endforeach()
elseif(MD7_SDK_BUILD STREQUAL "full")
	file(GLOB MD7_SDK_SOURCES "${{MD7_SDK_DIR}}/SDK/*.cpp")
else()
	message(FATAL_ERROR "MD7_SDK_BUILD must be full or core, got '${{MD7_SDK_BUILD}}'")
endif()

add_library(MD7TestSuit SHARED
	${{MD7_SDK_SOURCES}}
	"${{MD7_PLATFORM_SRC}}"
	"${{CMAKE_CURRENT_LIST_DIR}}/src/Validate.cpp")

target_include_directories(MD7TestSuit PRIVATE
	"${{MD7_SDK_DIR}}"
	"${{MD7_SDK_DIR}}/SDK"
	"${{CMAKE_CURRENT_LIST_DIR}}/src")

target_compile_features(MD7TestSuit PRIVATE cxx_std_20)

set(MD7_START_DELAY {1} CACHE STRING "Seconds from load to the first check, so a game injected at launch can finish loading")

target_compile_definitions(MD7TestSuit PRIVATE
	MD7_TARGET_PACKAGE="{0}"
	MD7_LOG_TAG="MD7TestSuit"
	MD7_START_DELAY=${{MD7_START_DELAY}})

# Needed by the generated SDK: offsetof on non-standard-layout types, narrowing enum values,
# and deliberately-unused padding fields that only exist to preserve struct layout.
target_compile_options(MD7TestSuit PRIVATE
	-Wno-invalid-offsetof
	-Wno-c++11-narrowing
	-Wno-unused-private-field
	-fvisibility=hidden)

if(ANDROID)
	target_link_libraries(MD7TestSuit PRIVATE log)
elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
	target_link_libraries(MD7TestSuit PRIVATE "-framework Foundation")
endif()
)CMAKE",
		                         GameName,
		                         MD7::Globals::GSettings.CppGenerator.TestSuitStartDelay,
		                         CoreFunctions,
		                         EngineFunctions);
	}

#ifdef __ANDROID__
	/* build.sh */
	{
		StreamType BuildSh(TestSuitFolder / "build.sh");
		BuildSh << fmt::format(R"BUILDSH(#!/usr/bin/env bash
# Builds the TestSuit validation library for the SDK next to this script.
#
#   ./build.sh [--build debug|release]
#
# Asks whether to compile the full SDK or only the core sources the TestSuit calls into; every
# layout assertion is checked either way. MD7_SDK_BUILD=core|full answers it when another script calls this.
#
# Needs ANDROID_NDK_HOME (or ANDROID_NDK_ROOT, ANDROID_NDK), cmake 3.22+.
set -euo pipefail

HERE="$(cd "$(dirname "${{BASH_SOURCE[0]}}")" && pwd)"

RED='\033[0;31m'
GREEN='\033[0;32m'
CYAN='\033[0;36m'
YELLOW='\033[0;33m'
BOLD='\033[1m'
RESET='\033[0m'

log()     {{ echo -e "${{CYAN}}${{BOLD}}==> $*${{RESET}}"; }}
ok()      {{ echo -e "${{GREEN}}${{BOLD}}[ok] $*${{RESET}}"; }}
warn()    {{ echo -e "${{YELLOW}}${{BOLD}}[warn] $*${{RESET}}"; }}
err()     {{ echo -e "${{RED}}${{BOLD}}[error] $*${{RESET}}" >&2; }}
section() {{ echo; echo -e "${{CYAN}}${{BOLD}}┌── $1${{RESET}}"; }}
info()    {{ echo -e "${{CYAN}}│${{RESET}}   $*"; }}

BUILD_TYPE="release"

while [[ $# -gt 0 ]]; do
	case "$1" in
		--build) BUILD_TYPE="$2"; shift 2 ;;
		-h|--help)
			echo "Usage: $(basename "$0") [--build debug|release]"
			exit 0 ;;
		*) err "Unknown option: $1"; exit 1 ;;
	esac
done

case "$BUILD_TYPE" in
	debug|release) ;;
	*) err "Invalid --build '$BUILD_TYPE' (must be debug or release)"; exit 1 ;;
esac

# A full SDK can take many minutes to compile; core still compiles every layout assertion.
SDK_BUILD="${{MD7_SDK_BUILD:-}}"
while [[ -z "$SDK_BUILD" ]]; do
	read -rp "  Compile the full SDK, or only the core sources the TestSuit needs? [core/full] (core): " SDK_BUILD || true
	SDK_BUILD="${{SDK_BUILD:-core}}"
	case "$SDK_BUILD" in core|full) ;; *) warn "Answer core or full"; SDK_BUILD="" ;; esac
done

case "$SDK_BUILD" in
	core|full) ;;
	*) err "Invalid MD7_SDK_BUILD '$SDK_BUILD' (must be core or full)"; exit 1 ;;
esac

if [[ "$BUILD_TYPE" == "debug" ]]; then CMAKE_BUILD_TYPE="Debug"; else CMAKE_BUILD_TYPE="Release"; fi

BUILD_DIR="$HERE/build/android/$BUILD_TYPE"

NDK="${{ANDROID_NDK_HOME:-${{ANDROID_NDK_ROOT:-${{ANDROID_NDK:-}}}}}}"

if [[ -z "$NDK" || ! -d "$NDK" ]]; then
	err "Set ANDROID_NDK_HOME to your NDK path"
	exit 1
fi

TOOLCHAIN="$NDK/build/cmake/android.toolchain.cmake"

if [[ ! -f "$TOOLCHAIN" ]]; then
	err "No toolchain at $TOOLCHAIN"
	exit 1
fi

# ABI matching the dump - not user-selectable.
ANDROID_ABI="{0}"

section "Android ($ANDROID_ABI, $CMAKE_BUILD_TYPE, $SDK_BUILD SDK)"
info "Configuring..."
cmake -S "$HERE" -B "$BUILD_DIR" \
	-DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
	-DANDROID_ABI="$ANDROID_ABI" \
	-DANDROID_PLATFORM=android-24 \
	-DCMAKE_BUILD_TYPE="$CMAKE_BUILD_TYPE" \
	-DMD7_SDK_BUILD="$SDK_BUILD" \
	-G Ninja

cmake --build "$BUILD_DIR" --parallel

SO=$(find "$BUILD_DIR" -maxdepth 1 -name 'lib*.so' | head -1)
ok "Android: $SO ($(du -h "$SO" | cut -f1))"
)BUILDSH",
		                       Utils::Memory::Is32Bit() ? "armeabi-v7a" : "arm64-v8a");

		fs::permissions(TestSuitFolder / "build.sh",
		                fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read | fs::perms::others_exec,
		                fs::perm_options::add,
		                Ec);
	}

	/* build.cmd */
	{
		StreamType BuildCmd(TestSuitFolder / "build.cmd");
		BuildCmd << Utils::String::ToCRLF(fmt::format(R"BUILDCMD(@echo off
:: Re-launches itself so every exit path pauses before the window closes; MD7_NO_PAUSE skips this when another of our scripts calls it.
IF "%~1"=="--md7-inner" (
	SHIFT /1
	GOTO :main
)

:: Through call: a bare cmd /c drops an EXIT /B code raised inside a parenthesized block.
cmd /c "call "%~f0" --md7-inner %*"
SET "_MD7_EC=%ERRORLEVEL%"
IF NOT DEFINED MD7_NO_PAUSE (
	echo.
	pause
)
EXIT /B %_MD7_EC%

:main
setlocal enabledelayedexpansion

FOR /F "delims=" %%E IN ('echo prompt $E^| cmd') DO SET "ESC=%%E"
SET "_CYAN=%ESC%[36;1m"
SET "_GREEN=%ESC%[32;1m"
SET "_YELLOW=%ESC%[33;1m"
SET "_RED=%ESC%[31;1m"
SET "_RESET=%ESC%[0m"

SET "HERE=%~dp0"
IF "%HERE:~-1%"=="\" SET "HERE=%HERE:~0,-1%"

SET "BUILD_TYPE=release"

:parse_args
IF "%~1"=="" GOTO :end_parse
IF /I "%~1"=="--build" (
	SET "BUILD_TYPE=%~2"
	SHIFT /1
	SHIFT /1
	GOTO :parse_args
)
IF /I "%~1"=="-h" ( echo Usage: %~nx0 [--build debug^|release] & EXIT /B 0 )
IF /I "%~1"=="--help" ( echo Usage: %~nx0 [--build debug^|release] & EXIT /B 0 )
CALL :err "Unknown option: %~1"
EXIT /B 1
:end_parse

REM MD7_SDK_BUILD=core|full answers the SDK question when another script calls this.
SET "SDK_BUILD=%MD7_SDK_BUILD%"
IF "%SDK_BUILD%"=="" CALL :ask_sdk
IF /I NOT "%SDK_BUILD%"=="full" IF /I NOT "%SDK_BUILD%"=="core" (
	CALL :err "Invalid MD7_SDK_BUILD '%SDK_BUILD%' (must be core or full)"
	EXIT /B 1
)

IF /I "%BUILD_TYPE%"=="debug" (
	SET "CMAKE_BUILD_TYPE=Debug"
) ELSE IF /I "%BUILD_TYPE%"=="release" (
	SET "CMAKE_BUILD_TYPE=Release"
) ELSE (
	CALL :err "Invalid --build '%BUILD_TYPE%' (must be debug or release)"
	EXIT /B 1
)

SET "NDK=%ANDROID_NDK_HOME%"
IF "%NDK%"=="" SET "NDK=%ANDROID_NDK_ROOT%"
IF "%NDK%"=="" SET "NDK=%ANDROID_NDK%"
IF "%NDK%"=="" (
	CALL :err "Set ANDROID_NDK_HOME to your NDK path"
	EXIT /B 1
)

SET "TOOLCHAIN=%NDK%\build\cmake\android.toolchain.cmake"
IF NOT EXIST "%TOOLCHAIN%" (
	CALL :err "No toolchain at %TOOLCHAIN%"
	EXIT /B 1
)

REM ABI matching the dump - not user-selectable.
SET "ANDROID_ABI={0}"

SET "BUILD_DIR=%HERE%\build\android\%BUILD_TYPE%"

CALL :section "Android (%ANDROID_ABI%, %CMAKE_BUILD_TYPE%, %SDK_BUILD% SDK)"
CALL :info "Configuring..."
cmake -S "%HERE%" -B "%BUILD_DIR%" -DCMAKE_TOOLCHAIN_FILE="%TOOLCHAIN%" -DANDROID_ABI=%ANDROID_ABI% -DANDROID_PLATFORM=android-24 -DCMAKE_BUILD_TYPE=%CMAKE_BUILD_TYPE% -DMD7_SDK_BUILD=%SDK_BUILD% -G Ninja
IF !ERRORLEVEL! NEQ 0 EXIT /B 1

cmake --build "%BUILD_DIR%" --parallel
IF !ERRORLEVEL! NEQ 0 EXIT /B 1

CALL :ok "Build complete: %BUILD_DIR%"
EXIT /B 0

:log
echo !_CYAN!==^> %~1!_RESET!
GOTO :EOF

:section
echo.
echo !_CYAN!+-- %~1!_RESET!
GOTO :EOF

:info
echo !_CYAN!^|!_RESET!   %~1
GOTO :EOF

:ok
echo !_GREEN![ok] %~1!_RESET!
GOTO :EOF

:warn
echo !_YELLOW![warn] %~1!_RESET!
GOTO :EOF

:err
echo !_RED![error] %~1!_RESET! 1>&2
GOTO :EOF

:: A full SDK can take many minutes to compile; core still compiles every layout assertion.
:ask_sdk
SET "SDK_BUILD="
SET /P "SDK_BUILD=  Compile the full SDK, or only the core sources the TestSuit needs? [core/full] (core): "
IF "!SDK_BUILD!"=="" SET "SDK_BUILD=core"
IF /I "!SDK_BUILD!"=="core" GOTO :EOF
IF /I "!SDK_BUILD!"=="full" GOTO :EOF
CALL :warn "Answer core or full"
GOTO :ask_sdk
)BUILDCMD",
		                                              Utils::Memory::Is32Bit() ? "armeabi-v7a" : "arm64-v8a"));
	}
#elif defined(__APPLE__)
	/* build.sh */
	{
		StreamType BuildSh(TestSuitFolder / "build.sh");
		BuildSh << R"BUILDSH(#!/usr/bin/env bash
# Builds the TestSuit validation library for the SDK next to this script.
#
#   ./build.sh [--build debug|release] [--target dylib|theos] [--scheme rootless|rootful|roothide]
#
# Asks whether to compile the full SDK or only the core sources the TestSuit calls into; every
# layout assertion is checked either way. MD7_SDK_BUILD=core|full answers it when another script calls this.
# The theos target also asks for the Theos packaging scheme unless --scheme gives it.
#
# dylib needs Xcode command-line tools, cmake 3.22+. theos needs $THEOS set.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

RED='\033[0;31m'
GREEN='\033[0;32m'
CYAN='\033[0;36m'
YELLOW='\033[0;33m'
BOLD='\033[1m'
RESET='\033[0m'

log()     { echo -e "${CYAN}${BOLD}==> $*${RESET}"; }
ok()      { echo -e "${GREEN}${BOLD}[ok] $*${RESET}"; }
warn()    { echo -e "${YELLOW}${BOLD}[warn] $*${RESET}"; }
err()     { echo -e "${RED}${BOLD}[error] $*${RESET}" >&2; }
section() { echo; echo -e "${CYAN}${BOLD}┌── $1${RESET}"; }
info()    { echo -e "${CYAN}│${RESET}   $*"; }

# Asks a yes/no question, default Y unless $2 says otherwise; shows [Y/n]/[y/N].
confirm() {
	local default="${2:-Y}" hint reply
	if [[ "$default" =~ ^[Yy]$ ]]; then hint="Y/n"; else hint="y/N"; fi
	read -rp "  $1 [$hint] " reply
	reply="${reply:-$default}"
	[[ "$reply" =~ ^[Yy] ]]
}

BUILD_TYPE="release"
TARGET=""
SCHEME=""

while [[ $# -gt 0 ]]; do
	case "$1" in
		--build)  BUILD_TYPE="$2"; shift 2 ;;
		--target) TARGET="$2"; shift 2 ;;
		--scheme) SCHEME="$2"; shift 2 ;;
		-h|--help)
			echo "Usage: $(basename "$0") [--build debug|release] [--target dylib|theos] [--scheme rootless|rootful|roothide]"
			exit 0 ;;
		*) err "Unknown option: $1"; exit 1 ;;
	esac
done

case "$BUILD_TYPE" in
	debug|release) ;;
	*) err "Invalid --build '$BUILD_TYPE' (must be debug or release)"; exit 1 ;;
esac

if [[ -z "$TARGET" ]]; then
	section "Target"
	info "1) dylib  - standalone .dylib, load directly"
	info "2) theos  - MobileSubstrate tweak (.deb), installs onto a jailbroken device"
	read -rp "  Select target [1-2]: " target_choice
	case "$target_choice" in
		1) TARGET="dylib" ;;
		2) TARGET="theos" ;;
		*) err "Invalid selection"; exit 1 ;;
	esac
else
	case "$TARGET" in
		dylib|theos) ;;
		*) err "Invalid --target '$TARGET' (must be dylib or theos)"; exit 1 ;;
	esac
fi

if [[ -n "$SCHEME" && "$TARGET" != "theos" ]]; then
	err "--scheme is only valid with --target theos"
	exit 1
fi

if [[ "$TARGET" == "theos" && -z "$SCHEME" ]]; then
	section "Packaging scheme"
	info "1) rootless"
	info "2) rootful"
	info "3) roothide"
	read -rp "  Select scheme [1-3]: " scheme_choice
	case "$scheme_choice" in
		1) SCHEME="rootless" ;;
		2) SCHEME="rootful" ;;
		3) SCHEME="roothide" ;;
		*) err "Invalid selection"; exit 1 ;;
	esac
fi

# Theos has no "rootful" scheme module: its traditional layout is the empty scheme.
case "$SCHEME" in
	""|rootless|roothide) MAKE_SCHEME="$SCHEME" ;;
	rootful) MAKE_SCHEME="" ;;
	*) err "Invalid --scheme '$SCHEME' (must be rootless, rootful or roothide)"; exit 1 ;;
esac

# A full SDK can take many minutes to compile; core still compiles every layout assertion.
SDK_BUILD="${MD7_SDK_BUILD:-}"
while [[ -z "$SDK_BUILD" ]]; do
	read -rp "  Compile the full SDK, or only the core sources the TestSuit needs? [core/full] (core): " SDK_BUILD || true
	SDK_BUILD="${SDK_BUILD:-core}"
	case "$SDK_BUILD" in core|full) ;; *) warn "Answer core or full"; SDK_BUILD="" ;; esac
done

case "$SDK_BUILD" in
	core|full) ;;
	*) err "Invalid MD7_SDK_BUILD '$SDK_BUILD' (must be core or full)"; exit 1 ;;
esac

if [[ "$TARGET" == "dylib" ]]; then
	if [[ "$BUILD_TYPE" == "debug" ]]; then CMAKE_BUILD_TYPE="Debug"; else CMAKE_BUILD_TYPE="Release"; fi
	BUILD_DIR="$HERE/build/ios/$BUILD_TYPE"

	section "iOS dylib (arm64, $CMAKE_BUILD_TYPE, $SDK_BUILD SDK)"
	info "Configuring..."
	cmake -S "$HERE" -B "$BUILD_DIR" \
		-DCMAKE_SYSTEM_NAME=iOS \
		-DCMAKE_OSX_ARCHITECTURES=arm64 \
		-DCMAKE_OSX_SYSROOT=iphoneos \
		-DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 \
		-DCMAKE_BUILD_TYPE="$CMAKE_BUILD_TYPE" \
		-DMD7_SDK_BUILD="$SDK_BUILD" \
		-G Ninja

	cmake --build "$BUILD_DIR" --parallel

	DYLIB=$(find "$BUILD_DIR" -maxdepth 1 -name '*.dylib' | head -1)
	ok "iOS: $DYLIB"
	exit 0
fi

if [[ -z "${THEOS:-}" ]]; then
	err "THEOS env var is not set (e.g. export THEOS=~/theos)"
	exit 1
fi

section "Theos tweak ($SCHEME, $SDK_BUILD SDK)"
if [[ "$BUILD_TYPE" == "debug" ]]; then
	(cd "$HERE" && make package DEBUG=1 MD7_SDK_BUILD="$SDK_BUILD" THEOS_PACKAGE_SCHEME="$MAKE_SCHEME")
else
	(cd "$HERE" && make package FINALPACKAGE=1 MD7_SDK_BUILD="$SDK_BUILD" THEOS_PACKAGE_SCHEME="$MAKE_SCHEME")
fi

DEB=$(ls -t "$HERE/packages/"*.deb 2>/dev/null | head -1)
if [[ -z "$DEB" ]]; then
	err "No .deb found in packages/ after build"
	exit 1
fi
ok "Package: $DEB"

if ! confirm "Install onto a device now?" N; then
	exit 0
fi

section "Install"
read -rp "  Device IP: " device_ip
if [[ -z "$device_ip" ]]; then
	err "No device IP given"
	exit 1
fi

read -rp "  SSH port [22]: " device_port
device_port="${device_port:-22}"

info "Checking $device_ip:$device_port is reachable..."
# macOS nc takes the connect timeout from -G (-w alone waits ~75s); elsewhere -G means something else.
NC_TIMEOUT=(-w 3)
[[ "$(uname -s)" == "Darwin" ]] && NC_TIMEOUT=(-G 3 -w 3)
if command -v nc >/dev/null 2>&1 && ! nc -z "${NC_TIMEOUT[@]}" "$device_ip" "$device_port" 2>/dev/null; then
	warn "Couldn't reach $device_ip:$device_port"
	confirm "Try anyway?" N || exit 1
fi

# "install" alone fails: Theos's internal-install-check requires a package built in the *same*
# invocation, so install is chained after package again here rather than reusing the build above.
info "Installing..."
if [[ "$BUILD_TYPE" == "debug" ]]; then
	(cd "$HERE" && THEOS_DEVICE_IP="$device_ip" THEOS_DEVICE_PORT="$device_port" make package install DEBUG=1 MD7_SDK_BUILD="$SDK_BUILD" THEOS_PACKAGE_SCHEME="$MAKE_SCHEME")
else
	(cd "$HERE" && THEOS_DEVICE_IP="$device_ip" THEOS_DEVICE_PORT="$device_port" make package install FINALPACKAGE=1 MD7_SDK_BUILD="$SDK_BUILD" THEOS_PACKAGE_SCHEME="$MAKE_SCHEME")
fi

ok "Installed onto $device_ip:$device_port"
)BUILDSH";

		fs::permissions(TestSuitFolder / "build.sh",
		                fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read | fs::perms::others_exec,
		                fs::perm_options::add,
		                Ec);
	}
#endif

	/* clean.sh - shared; removes build/ for both platforms plus any Theos staging artifacts. */
	{
		StreamType CleanSh(TestSuitFolder / "clean.sh");
		CleanSh << R"CLEANSH(#!/usr/bin/env bash
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

RED='\033[0;31m'
GREEN='\033[0;32m'
CYAN='\033[0;36m'
YELLOW='\033[0;33m'
BOLD='\033[1m'
RESET='\033[0m'

log()     { echo -e "${CYAN}${BOLD}==> $*${RESET}"; }
ok()      { echo -e "${GREEN}${BOLD}[ok] $*${RESET}"; }
warn()    { echo -e "${YELLOW}${BOLD}[warn] $*${RESET}"; }
err()     { echo -e "${RED}${BOLD}[error] $*${RESET}" >&2; }
section() { echo; echo -e "${CYAN}${BOLD}┌── $1${RESET}"; }
info()    { echo -e "${CYAN}│${RESET}   $*"; }

usage() {
	echo "Usage: $(basename "$0") [--build debug|release] [-y|--yes]"
	echo ""
	echo "Omit --build to remove both configurations (and, on macOS, Theos artifacts)."
	echo "Without -y, everything that would be removed is listed first and you're asked to confirm."
}

# Asks a yes/no question, default Y unless $2 says otherwise; shows [Y/n]/[y/N]. Always "yes" under -y.
confirm() {
	[[ $AUTO_YES -eq 1 ]] && return 0

	local default="${2:-Y}" hint reply
	if [[ "$default" =~ ^[Yy]$ ]]; then hint="Y/n"; else hint="y/N"; fi
	read -rp "  $1 [$hint] " reply
	reply="${reply:-$default}"
	[[ "$reply" =~ ^[Yy] ]]
}

BUILD_TYPE=""
AUTO_YES=0

while [[ $# -gt 0 ]]; do
	case "$1" in
		--build)   BUILD_TYPE="$2"; shift 2 ;;
		-y|--yes)  AUTO_YES=1; shift ;;
		-h|--help) usage; exit 0 ;;
		*) err "Unknown option: $1"; echo ""; usage >&2; exit 1 ;;
	esac
done

case "$BUILD_TYPE" in
	""|debug|release) ;;
	*) err "Invalid --build '$BUILD_TYPE' (must be debug or release)"; exit 1 ;;
esac

configs=(debug release)
[[ -n "$BUILD_TYPE" ]] && configs=("$BUILD_TYPE")

TO_REMOVE=()

plan_dir() {
	# Explicit return 0: under set -e, a bare call to this function would otherwise abort the
	# whole script the first time a candidate directory doesn't exist - the common case.
	[[ -d "$1" ]] && TO_REMOVE+=("$1")
	return 0
}

for platform in android ios; do
	for config in "${configs[@]}"; do
		plan_dir "$HERE/build/$platform/$config"
	done
done

STAMP_COUNT=0

if [[ -z "$BUILD_TYPE" ]]; then
	plan_dir "$HERE/packages"
	plan_dir "$HERE/.theos"

	# Theos leaves .stamp markers behind since sources compile from outside TestSuit/.
	STAMP_COUNT="$(find "$HERE" -name '.stamp' -type f 2>/dev/null | wc -l | tr -d ' ')"
fi

if [[ ${#TO_REMOVE[@]} -eq 0 && "$STAMP_COUNT" -eq 0 ]]; then
	ok "Nothing to clean."
	exit 0
fi

section "Will remove"
for d in "${TO_REMOVE[@]}"; do
	info "${d#"$HERE/"}"
done
[[ "$STAMP_COUNT" -gt 0 ]] && info "${STAMP_COUNT} .stamp marker(s)"

confirm "Remove the above?" Y || { warn "Cancelled."; exit 0; }

REMOVED=0

for d in "${TO_REMOVE[@]}"; do
	log "  rm -rf ${d#"$HERE/"}"
	rm -rf "$d"
	REMOVED=$((REMOVED + 1))
done

[[ -d "$HERE/build" ]] && find "$HERE/build" -type d -empty -delete 2>/dev/null || true

if [[ "$STAMP_COUNT" -gt 0 ]]; then
	log "  rm .stamp markers ($STAMP_COUNT)"
	find "$HERE" -name '.stamp' -type f -delete 2>/dev/null || true
	find "$HERE" -mindepth 1 -type d -empty -delete 2>/dev/null || true
	REMOVED=$((REMOVED + 1))
fi

ok "Clean complete (${REMOVED} removed)."
)CLEANSH";

		fs::permissions(TestSuitFolder / "clean.sh",
		                fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read | fs::perms::others_exec,
		                fs::perm_options::add,
		                Ec);
	}

#ifdef __ANDROID__
	/* clean.cmd */
	{
		StreamType CleanCmd(TestSuitFolder / "clean.cmd");
		CleanCmd << Utils::String::ToCRLF(R"CLEANCMD(@echo off
:: Re-launches itself so every exit path pauses before the window closes; MD7_NO_PAUSE skips this when another of our scripts calls it.
IF "%~1"=="--md7-inner" (
	SHIFT /1
	GOTO :main
)

:: Through call: a bare cmd /c drops an EXIT /B code raised inside a parenthesized block.
cmd /c "call "%~f0" --md7-inner %*"
SET "_MD7_EC=%ERRORLEVEL%"
IF NOT DEFINED MD7_NO_PAUSE (
	echo.
	pause
)
EXIT /B %_MD7_EC%

:main
setlocal enabledelayedexpansion

FOR /F "delims=" %%E IN ('echo prompt $E^| cmd') DO SET "ESC=%%E"
SET "_CYAN=%ESC%[36;1m"
SET "_GREEN=%ESC%[32;1m"
SET "_YELLOW=%ESC%[33;1m"
SET "_RED=%ESC%[31;1m"
SET "_RESET=%ESC%[0m"

SET "HERE=%~dp0"
IF "%HERE:~-1%"=="\" SET "HERE=%HERE:~0,-1%"

SET "BUILD_TYPE="
SET "AUTO_YES=0"

:parse_args
IF "%~1"=="" GOTO :end_parse
IF /I "%~1"=="--build" ( SET "BUILD_TYPE=%~2" & SHIFT /1 & SHIFT /1 & GOTO :parse_args )
IF /I "%~1"=="-y" ( SET "AUTO_YES=1" & SHIFT /1 & GOTO :parse_args )
IF /I "%~1"=="--yes" ( SET "AUTO_YES=1" & SHIFT /1 & GOTO :parse_args )
IF /I "%~1"=="-h" ( CALL :usage & EXIT /B 0 )
IF /I "%~1"=="--help" ( CALL :usage & EXIT /B 0 )
CALL :err "Unknown option: %~1"
echo.
CALL :usage
EXIT /B 1
:end_parse

IF NOT "%BUILD_TYPE%"=="" IF /I NOT "%BUILD_TYPE%"=="debug" IF /I NOT "%BUILD_TYPE%"=="release" (
	CALL :err "Invalid --build '%BUILD_TYPE%' (must be debug or release)"
	EXIT /B 1
)

SET "_CONFIGS=debug release"
IF NOT "%BUILD_TYPE%"=="" SET "_CONFIGS=%BUILD_TYPE%"

SET /A _COUNT=0
FOR %%C IN (%_CONFIGS%) DO (
	IF EXIST "%HERE%\build\android\%%C" SET /A _COUNT+=1
)

IF !_COUNT! EQU 0 (
	CALL :ok "Nothing to clean."
	EXIT /B 0
)

CALL :section "Will remove"

SET /A _FOUND=0
FOR %%C IN (%_CONFIGS%) DO (
	IF EXIST "%HERE%\build\android\%%C" (
		CALL :info "build\android\%%C"
		SET /A _FOUND+=1
	)
)

CALL :confirm "Remove the above?" Y
IF NOT "!CONFIRM_RESULT!"=="1" (
	CALL :warn "Cancelled."
	EXIT /B 0
)

SET /A _REMOVED=0

FOR %%C IN (%_CONFIGS%) DO (
	IF EXIST "%HERE%\build\android\%%C" (
		CALL :info "rmdir /s /q build\android\%%C"
		rmdir /s /q "%HERE%\build\android\%%C"
		SET /A _REMOVED+=1
	)
)

:: Deepest first, so parents emptied by the removals above go too; rd without /s leaves non-empty ones.
FOR /F "delims=" %%D IN ('dir /S /B /AD "%HERE%\build" 2^>NUL ^| sort /R') DO rd "%%D" 2>NUL
rd "%HERE%\build" 2>NUL

CALL :ok "Clean complete (!_REMOVED! removed)."
EXIT /B 0

:usage
echo Usage: %~nx0 [--build debug^|release] [-y^|--yes]
echo.
echo Omit --build to remove both configurations.
echo Without -y, everything that would be removed is listed first and you're asked to confirm.
GOTO :EOF

:section
echo.
echo !_CYAN!+-- %~1!_RESET!
GOTO :EOF

:info
echo !_CYAN!^|!_RESET!   %~1
GOTO :EOF

:ok
echo !_GREEN![ok] %~1!_RESET!
GOTO :EOF

:warn
echo !_YELLOW![warn] %~1!_RESET!
GOTO :EOF

:err
echo !_RED![error] %~1!_RESET! 1>&2
GOTO :EOF

:: Asks a yes/no question (%~1, default %~2). Sets CONFIRM_RESULT to 1/0; shows [Y/n]/[y/N].
:: Always "yes" under -y.
:confirm
IF "!AUTO_YES!"=="1" ( SET "CONFIRM_RESULT=1" & GOTO :EOF )
SET "_CDEFAULT=%~2"
IF "!_CDEFAULT!"=="" SET "_CDEFAULT=Y"
IF /I "!_CDEFAULT!"=="Y" ( SET "_CHINT=Y/n" ) ELSE ( SET "_CHINT=y/N" )
SET "_CREPLY="
SET /P "_CREPLY=  %~1 [!_CHINT!] "
IF "!_CREPLY!"=="" SET "_CREPLY=!_CDEFAULT!"
IF /I "!_CREPLY:~0,1!"=="Y" ( SET "CONFIRM_RESULT=1" ) ELSE ( SET "CONFIRM_RESULT=0" )
GOTO :EOF
)CLEANCMD");
	}
#endif

#ifdef __ANDROID__
	/* Host.cpp */
	{
		StreamType HostSource(SrcFolder / "Host.cpp");
		HostSource << R"HOSTCPP(#include "Host.h"

#include <android/log.h>
#include <jni.h>

#include <cinttypes>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <thread>
#include <vector>

#ifndef MD7_LOG_TAG
	#define MD7_LOG_TAG "MD7TestSuit"
#endif

namespace
{
	struct FRange
	{
		uintptr_t Start;
		uintptr_t End;
	};

	std::vector<FRange> GReadable;
	std::mutex GReadableMutex;

	void LoadReadableRanges()
	{
		GReadable.clear();

		std::FILE* Maps = std::fopen("/proc/self/maps", "r");

		if (!Maps)
			return;

		char Line[512];

		while (std::fgets(Line, sizeof(Line), Maps))
		{
			uintptr_t Start = 0;
			uintptr_t End   = 0;
			char Perms[8]   = {};

			if (std::sscanf(Line, "%" SCNxPTR "-%" SCNxPTR " %7s", &Start, &End, Perms) != 3)
				continue;

			if (Perms[0] != 'r')
				continue;

			// Merge adjacent ranges so the lookup table stays small.
			if (!GReadable.empty() && GReadable.back().End == Start)
				GReadable.back().End = End;
			else
				GReadable.push_back({Start, End});
		}

		std::fclose(Maps);
	}
} // namespace

namespace Host
{
	void RefreshReadableRanges()
	{
		std::lock_guard<std::mutex> Lock(GReadableMutex);
		LoadReadableRanges();
	}

	bool IsReadable(uintptr_t Address, size_t Size)
	{
		if (Size == 0)
			return false;

		// ARM64 ignores the top byte of a pointer (TBI); strip it before comparing against
		// the untagged ranges /proc/self/maps reports, or a tagged pointer misses its own range.
		// Doesn't apply on arm32, which has no pointer tagging.
		if constexpr (sizeof(void*) == 8)
			Address &= 0x00FFFFFFFFFFFFFFull;

		if (!Address)
			return false;

		// Reject obviously bad pointers first. On arm32 any 32-bit value is already below the
		// upper bound, so that half of the check only applies on arm64.
		if (Address < 0x1000)
			return false;

		if constexpr (sizeof(void*) == 8)
		{
			if (Address >= (1ull << 48))
				return false;
		}

		std::lock_guard<std::mutex> Lock(GReadableMutex);

		if (GReadable.empty())
			LoadReadableRanges();

		const uintptr_t Last = Address + Size - 1;

		size_t Low  = 0;
		size_t High = GReadable.size();

		while (Low < High)
		{
			const size_t Mid = Low + ((High - Low) / 2);

			if (GReadable[Mid].End <= Address)
				Low = Mid + 1;
			else
				High = Mid;
		}

		return Low < GReadable.size() && Address >= GReadable[Low].Start && Last < GReadable[Low].End;
	}

	void Log(const char* Format, ...)
	{
		va_list Args;
		va_start(Args, Format);
		__android_log_vprint(ANDROID_LOG_INFO, MD7_LOG_TAG, Format, Args);
		va_end(Args);
	}

	// Per-thread fault state for RunGuarded; pthread_key_t instead of thread_local since TLS in a dlopen'd library is unreliable on some devices.
	struct FGuardState
	{
		sigjmp_buf FaultJump;
		bool bGuardActive = false;
	};

	pthread_key_t GGuardStateKey;
	pthread_once_t GGuardStateKeyOnce = PTHREAD_ONCE_INIT;

	void MakeGuardStateKey()
	{
		pthread_key_create(&GGuardStateKey, +[](void* Ptr) { delete static_cast<FGuardState*>(Ptr); });
	}

	FGuardState& GetGuardState()
	{
		pthread_once(&GGuardStateKeyOnce, &MakeGuardStateKey);

		// Only pthread_getspecific is async-signal-safe, so it's the only call the handler below may make.
		FGuardState* State = static_cast<FGuardState*>(pthread_getspecific(GGuardStateKey));
		if (!State)
		{
			State = new FGuardState();
			pthread_setspecific(GGuardStateKey, State);
		}
		return *State;
	}

	bool RunGuarded(const std::function<void()>& Body)
	{
		FGuardState& State = GetGuardState();

		struct FGuard
		{
			static void Handler(int Sig, siginfo_t*, void*)
			{
				FGuardState& State = GetGuardState();
				if (!State.bGuardActive)
				{
					// Not our fault - restore the default handler and let it report this crash normally.
					signal(Sig, SIG_DFL);
					raise(Sig);
					return;
				}

				State.bGuardActive = false;
				siglongjmp(State.FaultJump, 1);
			}
		};

		const int Signals[]         = {SIGSEGV, SIGBUS, SIGILL};
		struct sigaction Previous[3] = {};
		struct sigaction Action      = {};

		Action.sa_sigaction = &FGuard::Handler;
		Action.sa_flags     = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
		sigemptyset(&Action.sa_mask);

		for (size_t i = 0; i < 3; i++)
			sigaction(Signals[i], &Action, &Previous[i]);

		bool bOk = true;

		if (sigsetjmp(State.FaultJump, 1) == 0)
		{
			State.bGuardActive = true;
			Body();
			State.bGuardActive = false;
		}
		else
		{
			bOk = false;
		}

		// Always restore, or we'd consume the game's own crashes for the rest of the process.
		for (size_t i = 0; i < 3; i++)
			sigaction(Signals[i], &Previous[i], nullptr);

		return bOk;
	}
} // namespace Host

extern "C" jint JNIEXPORT JNI_OnLoad(JavaVM* vm, void* key)
{
	Host::Log("--- JNI_OnLoad ---");

	JNIEnv* env = nullptr;
	if (vm->GetEnv((void**)&env, JNI_VERSION_1_6) == JNI_OK)
	{
		Host::Log("JavaEnv: %p", env);
	}

	Host::Log("Running validation suite thread...");
	std::thread(RunValidationSuite).detach();

	return JNI_VERSION_1_6;
}
)HOSTCPP";
	}

	/* logcat.sh/.cmd - Android only, next to build/clean. */
	{
		StreamType LogcatSh(TestSuitFolder / "logcat.sh");
		LogcatSh << R"LOGCATSH(#!/usr/bin/env bash
#
# Tails the TestSuit's log tag.
#
#   ./logcat.sh [--clear]
#
set -euo pipefail

if [[ "${1:-}" == "--clear" ]]; then
	adb logcat -c
fi

adb logcat -v time -s MD7TestSuit:V
)LOGCATSH";

		fs::permissions(TestSuitFolder / "logcat.sh",
		                fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read | fs::perms::others_exec,
		                fs::perm_options::add,
		                Ec);
	}

	{
		StreamType LogcatCmd(TestSuitFolder / "logcat.cmd");
		LogcatCmd << Utils::String::ToCRLF(R"LOGCATCMD(@echo off
setlocal enabledelayedexpansion

:: Tails the TestSuit's log tag.
::
::   logcat.cmd [--clear]

IF /I "%~1"=="--clear" (
	adb logcat -c
)

adb logcat -v time -s MD7TestSuit:V

echo.
pause
)LOGCATCMD");
	}
#elif defined(__APPLE__)
	/* Host.mm - iOS */
	{
		StreamType HostSource(SrcFolder / "Host.mm");
		HostSource << R"HOSTMM(#include "Host.h"

#import <Foundation/Foundation.h>

#include <mach/mach.h>

#include <algorithm>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <thread>
#include <vector>

#ifndef MD7_LOG_TAG
	#define MD7_LOG_TAG "MD7TestSuit"
#endif

extern "C" kern_return_t mach_vm_region_recurse(vm_map_read_t target_task, mach_vm_address_t* address,
                                                 mach_vm_size_t* size, natural_t* nesting_depth,
                                                 vm_region_recurse_info_t info, mach_msg_type_number_t* infoCnt);

namespace
{
	struct FRange
	{
		uintptr_t Start;
		uintptr_t End;
	};

	std::vector<FRange> GReadable;
	std::mutex GReadableMutex;

	// Walks this task's own VM map to build a cache of readable ranges.
	void LoadReadableRanges()
	{
		GReadable.clear();

		mach_vm_address_t Address = 0;
		natural_t Depth           = 0;

		while (true)
		{
			mach_vm_size_t Size = 0;
			vm_region_submap_short_info_data_64_t Info{};
			mach_msg_type_number_t Count = VM_REGION_SUBMAP_SHORT_INFO_COUNT_64;

			const kern_return_t Kr = mach_vm_region_recurse(mach_task_self(), &Address, &Size, &Depth,
			                                                 reinterpret_cast<vm_region_recurse_info_t>(&Info), &Count);

			if (Kr != KERN_SUCCESS)
				break;

			// A submap is a nested page directory, not a real region - step into it in place.
			if (Info.is_submap)
			{
				Depth++;
				continue;
			}

			const mach_vm_address_t Next = Address + Size;
			if (Next <= Address)
				break;

			if ((Info.protection & VM_PROT_READ) != 0)
			{
				const uintptr_t Start = static_cast<uintptr_t>(Address);
				const uintptr_t End   = static_cast<uintptr_t>(Next);

				// Merge adjacent ranges so the lookup table stays small.
				if (!GReadable.empty() && GReadable.back().End == Start)
					GReadable.back().End = End;
				else
					GReadable.push_back({Start, End});
			}

			Address = Next;
		}
	}
} // namespace

namespace Host
{
	void RefreshReadableRanges()
	{
		std::lock_guard<std::mutex> Lock(GReadableMutex);
		LoadReadableRanges();
	}

	// Per-thread fault state for RunGuarded; pthread_key_t instead of thread_local since TLS in a dlopen'd library is unreliable on some devices.
	struct FGuardState
	{
		sigjmp_buf FaultJump;
		bool bGuardActive = false;
	};

	pthread_key_t GGuardStateKey;
	pthread_once_t GGuardStateKeyOnce = PTHREAD_ONCE_INIT;

	void MakeGuardStateKey()
	{
		pthread_key_create(&GGuardStateKey, +[](void* Ptr) { delete static_cast<FGuardState*>(Ptr); });
	}

	FGuardState& GetGuardState()
	{
		pthread_once(&GGuardStateKeyOnce, &MakeGuardStateKey);

		// Only pthread_getspecific is async-signal-safe, so it's the only call the handler below may make.
		FGuardState* State = static_cast<FGuardState*>(pthread_getspecific(GGuardStateKey));
		if (!State)
		{
			State = new FGuardState();
			pthread_setspecific(GGuardStateKey, State);
		}
		return *State;
	}

	bool RunGuarded(const std::function<void()>& Body)
	{
		FGuardState& State = GetGuardState();

		struct FGuard
		{
			static void Handler(int Sig, siginfo_t*, void*)
			{
				FGuardState& State = GetGuardState();
				if (!State.bGuardActive)
				{
					// Not our fault - restore the default handler and let it report this crash normally.
					signal(Sig, SIG_DFL);
					raise(Sig);
					return;
				}

				State.bGuardActive = false;
				siglongjmp(State.FaultJump, 1);
			}
		};

		const int Signals[]         = {SIGSEGV, SIGBUS, SIGILL};
		struct sigaction Previous[3] = {};
		struct sigaction Action      = {};

		Action.sa_sigaction = &FGuard::Handler;
		Action.sa_flags     = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
		sigemptyset(&Action.sa_mask);

		for (size_t i = 0; i < 3; i++)
			sigaction(Signals[i], &Action, &Previous[i]);

		bool bOk = true;

		if (sigsetjmp(State.FaultJump, 1) == 0)
		{
			State.bGuardActive = true;
			Body();
			State.bGuardActive = false;
		}
		else
		{
			bOk = false;
		}

		// Always restore, or we'd swallow the game's own crashes for the rest of the process.
		for (size_t i = 0; i < 3; i++)
			sigaction(Signals[i], &Previous[i], nullptr);

		return bOk;
	}

	bool IsReadable(uintptr_t Address, size_t Size)
	{
		if (Size == 0)
			return false;

		// ARM64 ignores the top byte of a pointer (TBI); strip it before comparing against
		// the untagged ranges mach_vm_region_recurse reports, or a tagged pointer misses its
		// own range.
		if constexpr (sizeof(void*) == 8)
			Address &= 0x00FFFFFFFFFFFFFFull;

		if (!Address)
			return false;

		std::lock_guard<std::mutex> Lock(GReadableMutex);

		if (GReadable.empty())
			LoadReadableRanges();

		const uintptr_t Last = Address + Size - 1;

		size_t Low  = 0;
		size_t High = GReadable.size();

		while (Low < High)
		{
			const size_t Mid = Low + ((High - Low) / 2);

			if (GReadable[Mid].End <= Address)
				Low = Mid + 1;
			else
				High = Mid;
		}

		return Low < GReadable.size() && Address >= GReadable[Low].Start && Last < GReadable[Low].End;
	}

	void Log(const char* Format, ...)
	{
		va_list Args;
		va_start(Args, Format);
		char Buffer[1024];
		std::vsnprintf(Buffer, sizeof(Buffer), Format, Args);
		va_end(Args);

		NSLog(@"[%s] %s", MD7_LOG_TAG, Buffer);
	}
} // namespace Host

__attribute__((constructor)) static void onLoad()
{
	Host::Log("TestSuit dylib loaded.");
	std::thread(RunValidationSuite).detach();
}
)HOSTMM";
	}

	/* Theos tweak build - iOS's second build path, scoped to just the dumped app via its own .plist. */
	{
		StreamType TheosMakefile(TestSuitFolder / "Makefile");
		TheosMakefile << fmt::format(R"THEOSMK(## Generated TestSuit — iOS Theos tweak build
## Build from this directory: make package

THEOS_PACKAGE_SCHEME ?= rootless
TARGET  = iphone:clang:latest:14.0
ARCHS   = arm64

SDK_DIR = ..

include $(THEOS)/makefiles/common.mk

TWEAK_NAME = MD7TestSuit

# core compiles only the SDK sources the TestSuit calls into; Validate.cpp still checks every layout assertion.
MD7_SDK_BUILD ?= full
ifeq ($(MD7_SDK_BUILD),core)
MD7_SDK_SOURCES = $(wildcard $(SDK_DIR)/SDK/Basic.cpp $(SDK_DIR)/SDK/{1} $(SDK_DIR)/SDK/{2})
else
MD7_SDK_SOURCES = $(wildcard $(SDK_DIR)/SDK/*.cpp)
endif

MD7TestSuit_FILES = src/Validate.cpp src/Host.mm $(MD7_SDK_SOURCES)

MD7TestSuit_CCFLAGS = \
    -std=c++20 \
    -DMD7_TARGET_PACKAGE=\"{0}\" \
    -DMD7_LOG_TAG=\"MD7TestSuit\" \
    -Wno-invalid-offsetof \
    -Wno-c++11-narrowing \
    -Wno-unused-private-field \
    -fno-modules \
    -I$(SDK_DIR) \
    -I$(SDK_DIR)/SDK \
    -Isrc

MD7TestSuit_FRAMEWORKS = Foundation

include $(THEOS_MAKE_PATH)/tweak.mk
)THEOSMK",
		                             GameName,
		                             CoreFunctions,
		                             EngineFunctions);
	}

	{
		StreamType TheosControl(TestSuitFolder / "control");
		TheosControl << fmt::format(R"THEOSCTRL(Package: io.mobile.dumper7.testsuit
Name: MD7TestSuit
Version: 1.0.0
Architecture: iphoneos-arm
Description: Generated SDK validation suite for {0}
Maintainer: MobileDumper-7
Author: MobileDumper-7
Section: Tweaks
Depends: mobilesubstrate (>= 0.9.5000))THEOSCTRL",
		                            GameName);
	}

	{
		// Theos's packaging step requires this exact name (<TWEAK_NAME>.plist) or "Filter.plist" -
		// a per-game filename here isn't recognized and fails the build.
		StreamType TheosPlist(TestSuitFolder / "Filter.plist");
		TheosPlist << fmt::format(R"THEOSPLIST({{ Filter = {{ Bundles = ( "{0}" ); }}; }}
)THEOSPLIST",
		                          GameName);
	}
#endif
}

void CppGenerator::Generate()
{
	// Generate SDK.hpp with sorted packages
	StreamType SdkHpp(MainFolder / "SDK.hpp");
	GenerateSDKHeader(SdkHpp);

	// Generate PropertyFixup.hpp
	StreamType PropertyFixup(MainFolder / "PropertyFixup.hpp");
	GeneratePropertyFixupFile(PropertyFixup);

	// Generate NameCollisions.inl file containing forward declarations for classes in namespaces (potentially requires lock)
	StreamType NameCollisionsInl(MainFolder / "NameCollisions.inl");
	GenerateNameCollisionsInl(NameCollisionsInl);

	// Generate UnrealContainers.hpp
	StreamType UnrealContainers(MainFolder / "UnrealContainers.hpp");
	GenerateUnrealContainers(UnrealContainers);

	// Generate UtfN.hpp
	StreamType UnicodeLib(MainFolder / "UtfN.hpp");
	GenerateUnicodeLib(UnicodeLib);

	StreamType DebugAssertions;

	if (MD7::Globals::GSettings.Debug.bGenerateAssertionFile)
	{
		// Generate Assertions.inl file containing assertions on struct-size, struct-align and member offsets
		DebugAssertions.open(MainFolder / "Assertions.inl");
		WriteFileHead(DebugAssertions, nullptr, EFileType::DebugAssertions, "Debug assertions to verify member-offsets and struct-sizes");

		// GenerateDebugAssertions(DebugAssertions);
	}

	// Generate Basic.hpp and Basic.cpp files
	StreamType BasicHpp(Subfolder / "Basic.hpp");
	StreamType BasicCpp(Subfolder / "Basic.cpp");
	GenerateBasicFiles(BasicHpp, BasicCpp, (MD7::Globals::GSettings.Debug.bGenerateAssertionFile ? DebugAssertions : BasicHpp));


	// Generates all packages and writes them to files
	for (PackageInfoHandle Package : PackageManager::IterateOverPackageInfos())
	{
		if (Package.IsEmpty())
			continue;

		const std::string FileName     = MD7::Globals::GSettings.CppGenerator.FilePrefix + Package.GetName();
		const std::u8string U8FileName = reinterpret_cast<const std::u8string&>(FileName);

		StreamType ClassesFile;
		StreamType StructsFile;
		StreamType ParametersFile;
		StreamType FunctionsFile;

		/* Create files and handles namespaces and includes */
		if (Package.HasClasses())
		{
			ClassesFile = StreamType(Subfolder / (U8FileName + u8"_classes.hpp"));

			if (!ClassesFile.is_open())
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Error opening file \"{}_classes.hpp\"\n", FileName);

			WriteFileHead(ClassesFile, Package, EFileType::Classes);

			/* Write enum foward declarations before all of the classes */
			GenerateEnumFwdDeclarations(ClassesFile, Package, true);
		}

		if (Package.HasStructs() || Package.HasEnums())
		{
			StructsFile = StreamType(Subfolder / (U8FileName + u8"_structs.hpp"));

			if (!StructsFile.is_open())
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Error opening file \"{}_structs.hpp\"\n", FileName);

			WriteFileHead(StructsFile, Package, EFileType::Structs);

			/* Write enum foward declarations before all of the structs */
			GenerateEnumFwdDeclarations(StructsFile, Package, false);
		}

		if (Package.HasParameterStructs())
		{
			ParametersFile = StreamType(Subfolder / (U8FileName + u8"_parameters.hpp"));

			if (!ParametersFile.is_open())
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Error opening file \"{}_parameters.hpp\"\n", FileName);

			WriteFileHead(ParametersFile, Package, EFileType::Parameters);
		}

		if (Package.HasFunctions())
		{
			FunctionsFile = StreamType(Subfolder / (U8FileName + u8"_functions.cpp"));

			if (!FunctionsFile.is_open())
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Error opening file \"{}_functions.cpp\"\n", FileName);

			WriteFileHead(FunctionsFile, Package, EFileType::Functions);
		}

		const int32 PackageIndex = Package.GetIndex();

		/*
		 * Generate classes/structs/enums/functions directly into the respective files
		 *
		 * Note: Some filestreams aren't opened but passed as parameters anyway because the function demands it, they are not used if they are closed
		 */
		for (int32 EnumIdx : Package.GetEnums())
		{
			GenerateEnum(ObjectArray::GetByIndex<UEEnum>(EnumIdx), StructsFile);
		}

		if (Package.HasStructs())
		{
			const DependencyManager& Structs = Package.GetSortedStructs();

			StreamType& FileForAssertions = MD7::Globals::GSettings.Debug.bGenerateAssertionFile ? DebugAssertions : StructsFile;

			DependencyManager::OnVisitCallbackType GenerateStructCallback = [&](int32 Index) -> void
			{
				GenerateStruct(ObjectArray::GetByIndex<UEStruct>(Index), StructsFile, FunctionsFile, ParametersFile, FileForAssertions, PackageIndex);
			};

			Structs.VisitAllNodesWithCallback(GenerateStructCallback);
		}

		if (Package.HasClasses())
		{
			const DependencyManager& Classes = Package.GetSortedClasses();

			StreamType& FileForAssertions = MD7::Globals::GSettings.Debug.bGenerateAssertionFile ? DebugAssertions : ClassesFile;

			DependencyManager::OnVisitCallbackType GenerateClassCallback = [&](int32 Index) -> void
			{
				GenerateStruct(ObjectArray::GetByIndex<UEStruct>(Index), ClassesFile, FunctionsFile, ParametersFile, FileForAssertions, PackageIndex);
			};

			Classes.VisitAllNodesWithCallback(GenerateClassCallback);
		}


		/* Closes any namespaces if required */
		if (Package.HasClasses())
			WriteFileEnd(ClassesFile, EFileType::Classes);

		if (Package.HasStructs() || Package.HasEnums())
			WriteFileEnd(StructsFile, EFileType::Structs);

		if (Package.HasParameterStructs())
			WriteFileEnd(ParametersFile, EFileType::Parameters);

		if (Package.HasFunctions())
			WriteFileEnd(FunctionsFile, EFileType::Functions);
	}

	if (MD7::Globals::GSettings.Debug.bGenerateAssertionFile)
	{
		WriteFileEnd(DebugAssertions, EFileType::DebugAssertions);
	}

	if (MD7::Globals::GSettings.Generator.bGenerateCppSDK && MD7::Globals::GSettings.CppGenerator.bGenerateSDKCompilationTest)
		GenerateTestSuit();
}

void CppGenerator::InitPredefinedMembers()
{
	static auto SortMembers = [](std::vector<PredefinedMember>& Members) -> void
	{
		std::sort(Members.begin(), Members.end(), ComparePredefinedMembers);
	};

	/* Assumes Members to be sorted */
	static auto InitStructSize = [](PredefinedStruct& Struct) -> void
	{
		if (Struct.Size > 0x0)
			return;

		if (Struct.Properties.empty() && Struct.Super)
			Struct.Size = Struct.Super->Size;

		const PredefinedMember& LastMember = Struct.Properties[Struct.Properties.size() - 1];
		Struct.Size                        = LastMember.Offset + LastMember.Size;
	};

	// Initialize core predefined members shared with IDAMappingGenerator
	InitCorePredefinedMembers(PredefinedMembers);

	PredefinedElements& UObjectPredefs = PredefinedMembers[ObjectArray::FindClassFast("Object").GetIndex()];

	// Add FNativeFuncPtr typedef to UFunction and change ExecFunction type
	PredefinedElements& UFunctionPredefs = PredefinedMembers[ObjectArray::FindClassFast("Function").GetIndex()];
	UFunctionPredefs.Members.insert(UFunctionPredefs.Members.begin(),
	                                PredefinedMember{
	                                    .Comment           = "NOT AUTO-GENERATED PROPERTY",
	                                    .Type              = "using FNativeFuncPtr = void (*)(void* Context, void* TheStack, void* Result)",
	                                    .Name              = "",
	                                    .Offset            = 0x0,
	                                    .Size              = 0x00,
	                                    .ArrayDim          = 0x1,
	                                    .Alignment         = 0x0,
	                                    .bIsStatic         = true,
	                                    .bIsZeroSizeMember = true,
	                                    .bIsBitField       = false,
	                                    .BitIndex          = 0xFF});

	// Change ExecFunction type from "void*" to "FNativeFuncPtr"
	for (PredefinedMember& Member : UFunctionPredefs.Members)
	{
		if (Member.Name == "ExecFunction")
		{
			Member.Type = "FNativeFuncPtr";
			break;
		}
	}

	// Fields the dumper reads through a hook are emitted too, so the SDK reads them through the same getters.
	{
		auto MakeHookedMember = [](std::string Type, std::string Name, int32 Offset, int32 Size, int32 Alignment) -> PredefinedMember
		{
			return PredefinedMember{
			    .Comment           = "NOT AUTO-GENERATED PROPERTY",
			    .Type              = std::move(Type),
			    .Name              = std::move(Name),
			    .Offset            = Offset,
			    .Size              = Size,
			    .ArrayDim          = 0x1,
			    .Alignment         = Alignment,
			    .bIsStatic         = false,
			    .bIsZeroSizeMember = false,
			    .bIsBitField       = false,
			    .BitIndex          = 0xFF};
		};

		// Skipped where the offset is unknown, or where a reflected or predefined member already holds the bytes.
		auto CanAdd = [](const UEStruct& Struct, const PredefinedElements& Predefs, int32 Offset, int32 Size) -> bool
		{
			if (Offset == -1)
				return false;

			for (const UEProperty& Property : Struct.GetProperties())
			{
				if (Property.GetOffset() < Offset + Size && Offset < Property.GetOffset() + Property.GetSize())
					return false;
			}

			for (const PredefinedMember& Member : Predefs.Members)
			{
				if (!Member.bIsStatic && Member.Offset < Offset + Size && Offset < Member.Offset + Member.Size)
					return false;
			}

			return true;
		};

		const UEClass FunctionClass = ObjectArray::FindClassFast("Function");
		const int32 NumParamsOffset = MD7::Globals::GOffsets.UFunction.NumParams;
		const int32 ParamSizeOffset = MD7::Globals::GOffsets.UFunction.ParamSize;

		if (CanAdd(FunctionClass, UFunctionPredefs, NumParamsOffset, sizeof(uint8)))
			UFunctionPredefs.Members.push_back(MakeHookedMember("uint8", "NumParams", NumParamsOffset, sizeof(uint8), alignof(uint8)));

		if (CanAdd(FunctionClass, UFunctionPredefs, ParamSizeOffset, sizeof(uint16)))
			UFunctionPredefs.Members.push_back(MakeHookedMember("uint16", "ParamSize", ParamSizeOffset, sizeof(uint16), alignof(uint16)));

		SortMembers(UFunctionPredefs.Members);

		const UEClass ClassClass          = ObjectArray::FindClassFast("Class");
		PredefinedElements& UClassPredefs = PredefinedMembers[ClassClass.GetIndex()];
		const int32 InterfacesOffset      = MD7::Globals::GOffsets.UClass.ImplementedInterfaces;

		if (CanAdd(ClassClass, UClassPredefs, InterfacesOffset, sizeof(TArray<int>)))
		{
			UClassPredefs.Members.push_back(PredefinedMember{
			    .Comment           = "NOT AUTO-GENERATED PROPERTY",
			    .Type              = "struct FImplementedInterface { class UClass* Class; int32 PointerOffset; bool bImplementedByK2; }",
			    .Name              = "",
			    .Offset            = 0x0,
			    .Size              = 0x0,
			    .ArrayDim          = 0x1,
			    .Alignment         = 0x0,
			    .bIsStatic         = true,
			    .bIsZeroSizeMember = true,
			    .bIsBitField       = false,
			    .BitIndex          = 0xFF});
			UClassPredefs.Members.push_back(MakeHookedMember("class TArray<FImplementedInterface>", "ImplementedInterfaces", InterfacesOffset, sizeof(TArray<int>), alignof(TArray<int>)));

			SortMembers(UClassPredefs.Members);
		}
	}

	// UEnum::Names takes the element layout UEEnum::GetNameValuePairs reads, which differs between engine versions.
	{
		PredefinedElements& UEnumPredefs = PredefinedMembers[ObjectArray::FindClassFast("Enum").GetIndex()];

		auto MakeMember = [](std::string Type, std::string Name, int32 Offset, int32 Size, int32 Alignment) -> PredefinedMember
		{
			return PredefinedMember{
			    .Comment           = "NOT AUTO-GENERATED PROPERTY",
			    .Type              = std::move(Type),
			    .Name              = std::move(Name),
			    .Offset            = Offset,
			    .Size              = Size,
			    .ArrayDim          = 0x1,
			    .Alignment         = Alignment,
			    .bIsStatic         = false,
			    .bIsZeroSizeMember = false,
			    .bIsBitField       = false,
			    .BitIndex          = 0xFF};
		};

		auto MakeDeclaration = [](std::string Type) -> PredefinedMember
		{
			return PredefinedMember{
			    .Comment           = "NOT AUTO-GENERATED PROPERTY",
			    .Type              = std::move(Type),
			    .Name              = "",
			    .Offset            = 0x0,
			    .Size              = 0x0,
			    .ArrayDim          = 0x1,
			    .Alignment         = 0x0,
			    .bIsStatic         = true,
			    .bIsZeroSizeMember = true,
			    .bIsBitField       = false,
			    .BitIndex          = 0xFF};
		};

		constexpr int32 PtrSize = static_cast<int32>(sizeof(void*));
		const int32 NamesOffset = MD7::Globals::GOffsets.UEnum.Names;
		const int32 FNameSize   = MD7::Globals::GOffsets.FName.SizeOf;

		// In a pair the value follows the name at int64 alignment, on 32-bit ARM as well.
		const int32 ValueOffset   = Utils::Memory::AlignUp(FNameSize, static_cast<int32>(alignof(int64)));
		const std::string NamePad = ValueOffset > FNameSize ? fmt::format(" uint8 Pad_Name[0x{:X}];", ValueOffset - FNameSize) : "";

		if (InternalSettings::bIsNewUE5EnumNamesContainer)
		{
			// Names and values live in two arrays; bit 0 of each pointer is an allocation tag to mask off.
			UEnumPredefs.Members =
			    {
			        MakeMember("uintptr_t", "NamesData", NamesOffset - PtrSize, PtrSize, PtrSize),
			        MakeMember("uintptr_t", "ValuesData", NamesOffset, PtrSize, PtrSize),
			        MakeMember("int32", "NumValues", NamesOffset + PtrSize, sizeof(int32), alignof(int32)),
			    };
		}
		else if (InternalSettings::bIsEnumNameOnly)
		{
			UEnumPredefs.Members = {MakeMember("class TArray<class FName>", "Names", NamesOffset, sizeof(TArray<int>), alignof(TArray<int>))};
		}
		else if (InternalSettings::bIsSmallEnumValue)
		{
			// The value is the low byte of an int64 slot; the bytes after it are not cleared.
			UEnumPredefs.Members =
			    {
			        MakeDeclaration(fmt::format("struct alignas(0x{:X}) FEnumNameValuePair {{ class FName Key;{} uint8 Value; uint8 Pad_Value[0x{:X}]; }}", alignof(int64), NamePad, sizeof(int64) - 1)),
			        MakeMember("class TArray<FEnumNameValuePair>", "Names", NamesOffset, sizeof(TArray<int>), alignof(TArray<int>)),
			    };
		}

		SortMembers(UEnumPredefs.Members);
	}

	const UEStruct FInstancedStruct = ObjectArray::FindStructFast("InstancedStruct");
	if (FInstancedStruct && FInstancedStruct.GetStructSize() >= static_cast<int32>(sizeof(void*) * 2))
	{
		PredefinedElements& FInstancedStructPredefs = PredefinedMembers[FInstancedStruct.GetIndex()];
		FInstancedStructPredefs.Members =
		    {
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "UScriptStruct*",
		            .Name              = "ScriptStruct",
		            .Offset            = MD7::Globals::GOffsets.FInstancedStruct.ScriptStruct,
		            .Size              = sizeof(void*),
		            .ArrayDim          = 0x1,
		            .Alignment         = alignof(void*),
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "uint8*",
		            .Name              = "StructMemory",
		            .Offset            = MD7::Globals::GOffsets.FInstancedStruct.StructMemory,
		            .Size              = sizeof(void*),
		            .ArrayDim          = 0x1,
		            .Alignment         = alignof(void*),
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF}};

		// Some engine builds reflect these fields; the reflected property already describes those bytes.
		const std::vector<UEProperty> ReflectedProperties = FInstancedStruct.GetProperties();
		std::erase_if(FInstancedStructPredefs.Members, [&ReflectedProperties](const PredefinedMember& Member)
		{
			return std::any_of(ReflectedProperties.begin(), ReflectedProperties.end(), [&Member](const UEProperty& Property)
			{
				const int32 PropertyStart = Property.GetOffset();
				const int32 PropertyEnd   = PropertyStart + Property.GetSize() * Property.GetArrayDim();
				return PropertyStart < Member.Offset + Member.Size && Member.Offset < PropertyEnd;
			});
		});

		SortMembers(FInstancedStructPredefs.Members);
	}

	std::string PropertyTypePtr = InternalSettings::bUseFProperty ? "class FProperty*" : "class UProperty*";

	std::vector<PredefinedMember> PropertyMembers =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = InternalSettings::bUseUint8ArrayDim ? "uint8" : "int32",
	            .Name              = "ArrayDim",
	            .Offset            = MD7::Globals::GOffsets.Property.ArrayDim,
	            .Size              = InternalSettings::bUseUint8ArrayDim ? static_cast<int32>(sizeof(uint8)) : static_cast<int32>(sizeof(int32)),
	            .ArrayDim          = 0x1,
	            .Alignment         = InternalSettings::bUseUint8ArrayDim ? static_cast<int32>(alignof(uint8)) : static_cast<int32>(alignof(int32)),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "int32",
	            .Name              = "ElementSize",
	            .Offset            = MD7::Globals::GOffsets.Property.ElementSize,
	            .Size              = sizeof(int32),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(int32),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "uint64",
	            .Name              = "PropertyFlags",
	            .Offset            = MD7::Globals::GOffsets.Property.PropertyFlags,
	            .Size              = sizeof(uint64),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(uint64),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "int32",
	            .Name              = "Offset",
	            .Offset            = MD7::Globals::GOffsets.Property.Offset_Internal,
	            .Size              = sizeof(int32),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(int32),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	std::vector<PredefinedMember> BytePropertyMembers =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "class UEnum*",
	            .Name              = "Enum",
	            .Offset            = MD7::Globals::GOffsets.ByteProperty.Enum,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	std::vector<PredefinedMember> BoolPropertyMembers =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "uint8",
	            .Name              = "FieldSize",
	            .Offset            = MD7::Globals::GOffsets.BoolProperty.Base + MD7::Globals::GOffsets.BoolProperty.FieldSizeIndex,
	            .Size              = sizeof(uint8),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(uint8),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "uint8",
	            .Name              = "ByteOffset",
	            .Offset            = MD7::Globals::GOffsets.BoolProperty.Base + MD7::Globals::GOffsets.BoolProperty.ByteOffsetIndex,
	            .Size              = sizeof(uint8),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(uint8),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "uint8",
	            .Name              = "ByteMask",
	            .Offset            = MD7::Globals::GOffsets.BoolProperty.Base + MD7::Globals::GOffsets.BoolProperty.ByteMaskIndex,
	            .Size              = sizeof(uint8),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(uint8),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "uint8",
	            .Name              = "FieldMask",
	            .Offset            = MD7::Globals::GOffsets.BoolProperty.Base + MD7::Globals::GOffsets.BoolProperty.FieldMaskIndex,
	            .Size              = sizeof(uint8),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(uint8),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	std::vector<PredefinedMember> ObjectPropertyBaseMembers =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "class UClass*",
	            .Name              = "PropertyClass",
	            .Offset            = MD7::Globals::GOffsets.ObjectProperty.PropertyClass,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	std::vector<PredefinedMember> ClassPropertyMembers =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "class UClass*",
	            .Name              = "MetaClass",
	            .Offset            = MD7::Globals::GOffsets.ClassProperty.MetaClass,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	std::vector<PredefinedMember> StructPropertyMembers =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "class UStruct*",
	            .Name              = "Struct",
	            .Offset            = MD7::Globals::GOffsets.StructProperty.Struct,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	std::vector<PredefinedMember> ArrayPropertyMembers =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = PropertyTypePtr,
	            .Name              = "InnerProperty",
	            .Offset            = MD7::Globals::GOffsets.ArrayProperty.Inner,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	std::vector<PredefinedMember> DelegatePropertyMembers =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "class UFunction*",
	            .Name              = "SignatureFunction",
	            .Offset            = MD7::Globals::GOffsets.DelegateProperty.SignatureFunction,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	std::vector<PredefinedMember> MapPropertyMembers =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = PropertyTypePtr,
	            .Name              = "KeyProperty",
	            .Offset            = MD7::Globals::GOffsets.MapProperty.Base,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = PropertyTypePtr,
	            .Name              = "ValueProperty",
	            .Offset            = MD7::Globals::GOffsets.MapProperty.Base + (int)sizeof(void*),
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	std::vector<PredefinedMember> SetPropertyMembers =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = PropertyTypePtr,
	            .Name              = "ElementProperty",
	            .Offset            = MD7::Globals::GOffsets.SetProperty.ElementProp,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	std::vector<PredefinedMember> EnumPropertyMembers =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = PropertyTypePtr,
	            .Name              = "UnderlayingProperty",
	            .Offset            = MD7::Globals::GOffsets.EnumProperty.Base,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "class UEnum*",
	            .Name              = "Enum",
	            .Offset            = MD7::Globals::GOffsets.EnumProperty.Base + (int)sizeof(void*),
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	std::vector<PredefinedMember> FieldPathPropertyMembers =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "class FFieldClass*",
	            .Name              = "FieldClass",
	            .Offset            = MD7::Globals::GOffsets.FieldPathProperty.FieldClass,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	std::vector<PredefinedMember> OptionalPropertyMembers =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = PropertyTypePtr,
	            .Name              = "ValueProperty",
	            .Offset            = MD7::Globals::GOffsets.OptionalProperty.ValueProperty,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	SortMembers(UObjectPredefs.Members);
	SortMembers(UFunctionPredefs.Members);
	SortMembers(PredefinedMembers[ObjectArray::FindClassFast("Field").GetIndex()].Members);
	SortMembers(PredefinedMembers[ObjectArray::FindClassFast("Enum").GetIndex()].Members);
	SortMembers(PredefinedMembers[ObjectArray::FindClassFast("Struct").GetIndex()].Members);
	SortMembers(PredefinedMembers[ObjectArray::FindClassFast("Class").GetIndex()].Members);

	SortMembers(PropertyMembers);
	SortMembers(BytePropertyMembers);
	SortMembers(BoolPropertyMembers);
	SortMembers(ObjectPropertyBaseMembers);
	SortMembers(ClassPropertyMembers);
	SortMembers(StructPropertyMembers);
	SortMembers(ArrayPropertyMembers);
	SortMembers(DelegatePropertyMembers);
	SortMembers(MapPropertyMembers);
	SortMembers(SetPropertyMembers);
	SortMembers(FieldPathPropertyMembers);
	SortMembers(OptionalPropertyMembers);

	if (!InternalSettings::bUseFProperty)
	{
		auto AssignValueIfObjectIsFound = [](const std::string& ClassName, std::vector<PredefinedMember>&& Members) -> void
		{
			if (UEClass Class = ObjectArray::FindClassFast(ClassName))
				PredefinedMembers[Class.GetIndex()].Members = std::move(Members);
		};

		AssignValueIfObjectIsFound("Property", std::move(PropertyMembers));
		AssignValueIfObjectIsFound("ByteProperty", std::move(BytePropertyMembers));
		AssignValueIfObjectIsFound("BoolProperty", std::move(BoolPropertyMembers));
		AssignValueIfObjectIsFound("ObjectPropertyBase", std::move(ObjectPropertyBaseMembers));
		AssignValueIfObjectIsFound("ClassProperty", std::move(ClassPropertyMembers));
		AssignValueIfObjectIsFound("StructProperty", std::move(StructPropertyMembers));
		AssignValueIfObjectIsFound("DelegateProperty", std::move(DelegatePropertyMembers));
		AssignValueIfObjectIsFound("ArrayProperty", std::move(ArrayPropertyMembers));
		AssignValueIfObjectIsFound("MapProperty", std::move(MapPropertyMembers));
		AssignValueIfObjectIsFound("SetProperty", std::move(SetPropertyMembers));
		AssignValueIfObjectIsFound("EnumProperty", std::move(EnumPropertyMembers));

		// FieldPathProperty and OptionalProperty don't exist in UE versions which are using UProperty
	}
	else
	{
		/* Reserving enough space is required because otherwise the vector could reallocate and invalidate some structs' 'Super' pointer */
		PredefinedStructs.reserve(0x20);

		PredefinedStruct& FFieldClass   = PredefinedStructs.emplace_back(PredefinedStruct{
		      .UniqueName = "FFieldClass", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = false, .bIsClass = true, .Super = nullptr});
		PredefinedStruct& FFieldVariant = PredefinedStructs.emplace_back(PredefinedStruct{
		    .UniqueName = "FFieldVariant", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = false, .bIsClass = true, .Super = nullptr});

		PredefinedStruct& FField = PredefinedStructs.emplace_back(PredefinedStruct{
		    .UniqueName = "FField", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = false, .bIsClass = true, .Super = nullptr});

		PredefinedStruct& FProperty           = PredefinedStructs.emplace_back(PredefinedStruct{
		              .UniqueName = "FProperty", .Size = MD7::Globals::GOffsets.Property.SizeOf, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = false, .bIsClass = true, .Super = &FField /* FField */
        });
		PredefinedStruct& FByteProperty       = PredefinedStructs.emplace_back(PredefinedStruct{
		          .UniqueName = "FByteProperty", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .Super = &FProperty /* FProperty */
        });
		PredefinedStruct& FBoolProperty       = PredefinedStructs.emplace_back(PredefinedStruct{
		          .UniqueName = "FBoolProperty", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .Super = &FProperty /* FProperty */
        });
		PredefinedStruct& FObjectPropertyBase = PredefinedStructs.emplace_back(PredefinedStruct{
		    .UniqueName = "FObjectPropertyBase", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = false, .bIsClass = true, .Super = &FProperty /* FProperty */
		});
		PredefinedStruct& FClassProperty      = PredefinedStructs.emplace_back(PredefinedStruct{
		         .UniqueName = "FClassProperty", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .Super = &FObjectPropertyBase /* FObjectPropertyBase */
        });
		PredefinedStruct& FStructProperty     = PredefinedStructs.emplace_back(PredefinedStruct{
		        .UniqueName = "FStructProperty", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .Super = &FProperty /* FProperty */
        });
		PredefinedStruct& FArrayProperty      = PredefinedStructs.emplace_back(PredefinedStruct{
		         .UniqueName = "FArrayProperty", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .Super = &FProperty /* FProperty */
        });
		PredefinedStruct& FDelegateProperty   = PredefinedStructs.emplace_back(PredefinedStruct{
		      .UniqueName = "FDelegateProperty", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .Super = &FProperty /* FProperty */
        });
		PredefinedStruct& FMapProperty        = PredefinedStructs.emplace_back(PredefinedStruct{
		           .UniqueName = "FMapProperty", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .Super = &FProperty /* FProperty */
        });
		PredefinedStruct& FSetProperty        = PredefinedStructs.emplace_back(PredefinedStruct{
		           .UniqueName = "FSetProperty", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .Super = &FProperty /* FProperty */
        });
		PredefinedStruct& FEnumProperty       = PredefinedStructs.emplace_back(PredefinedStruct{
		          .UniqueName = "FEnumProperty", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .Super = &FProperty /* FProperty */
        });
		PredefinedStruct& FFieldPathProperty  = PredefinedStructs.emplace_back(PredefinedStruct{
		     .UniqueName = "FFieldPathProperty", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .Super = &FProperty /* FProperty */
        });
		PredefinedStruct& FOptionalProperty   = PredefinedStructs.emplace_back(PredefinedStruct{
		      .UniqueName = "FOptionalProperty", .Size = 0x0, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .Super = &FProperty /* FProperty */
        });

		FFieldClass.Properties =
		    {
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "FName",
		            .Name              = "Name",
		            .Offset            = MD7::Globals::GOffsets.FFieldClass.Name,
		            .Size              = MD7::Globals::GOffsets.FName.SizeOf,
		            .ArrayDim          = 0x1,
		            .Alignment         = MD7::Globals::GOffsets.FName.Alignment,
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "uint64",
		            .Name              = "CastFlags",
		            .Offset            = MD7::Globals::GOffsets.FFieldClass.CastFlags,
		            .Size              = sizeof(uint64),
		            .ArrayDim          = 0x1,
		            .Alignment         = alignof(uint64),
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		    };


		const int32 FFieldVariantSize = GetFFieldVariantSize();

		const int32 IdentifierOffset      = InternalSettings::bUseMaskForFieldOwner ? 0x0 : sizeof(void*);
		std::string UObjectIdentifierType = (InternalSettings::bUseMaskForFieldOwner ? "constexpr uint64" : "bool");
		std::string UObjectIdentifierName = (InternalSettings::bUseMaskForFieldOwner ? "UObjectMask = 0x1" : "bIsUObject");

		FFieldVariant.Properties =
		    {
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "using ContainerType = union { class FField* Field; class UObject* Object; }",
		            .Name              = "",
		            .Offset            = 0x0,
		            .Size              = sizeof(void*),
		            .ArrayDim          = 0x1,
		            .Alignment         = alignof(void*),
		            .bIsStatic         = true,
		            .bIsZeroSizeMember = true,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "ContainerType",
		            .Name              = "Container",
		            .Offset            = 0x0,
		            .Size              = sizeof(void*),
		            .ArrayDim          = 0x1,
		            .Alignment         = alignof(void*),
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		    };

		// Nothing to describe when the pointer is stored bare in its own 8 bytes: there is no
		// trailing flag to name, and no mask riding in the pointer either.
		if (InternalSettings::bUseMaskForFieldOwner || FFieldVariantSize > static_cast<int32>(sizeof(void*)))
		{
			FFieldVariant.Properties.push_back(PredefinedMember{
			    .Comment           = "NOT AUTO-GENERATED PROPERTY",
			    .Type              = UObjectIdentifierType,
			    .Name              = UObjectIdentifierName,
			    .Offset            = IdentifierOffset,
			    .Size              = 0x01,
			    .ArrayDim          = 0x1,
			    .Alignment         = 0x8,
			    .bIsStatic         = InternalSettings::bUseMaskForFieldOwner,
			    .bIsZeroSizeMember = false,
			    .bIsBitField       = false,
			    .BitIndex          = 0xFF});
		}


		FField.Properties =
		    {
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "void*",
		            .Name              = "VTable",
		            .Offset            = MD7::Globals::GOffsets.FField.Vft,
		            .Size              = sizeof(void*),
		            .ArrayDim          = 0x1,
		            .Alignment         = alignof(void*),
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "class FFieldClass*",
		            .Name              = "ClassPrivate",
		            .Offset            = MD7::Globals::GOffsets.FField.Class,
		            .Size              = sizeof(void*),
		            .ArrayDim          = 0x1,
		            .Alignment         = alignof(void*),
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "FFieldVariant",
		            .Name              = "Owner",
		            .Offset            = MD7::Globals::GOffsets.FField.Owner,
		            .Size              = FFieldVariantSize,
		            .ArrayDim          = 0x1,
		            .Alignment         = alignof(void*),
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "class FField*",
		            .Name              = "Next",
		            .Offset            = MD7::Globals::GOffsets.FField.Next,
		            .Size              = sizeof(void*),
		            .ArrayDim          = 0x1,
		            .Alignment         = alignof(void*),
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "FName",
		            .Name              = "Name",
		            .Offset            = MD7::Globals::GOffsets.FField.Name,
		            .Size              = MD7::Globals::GOffsets.FName.SizeOf,
		            .ArrayDim          = 0x1,
		            .Alignment         = MD7::Globals::GOffsets.FName.Alignment,
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		    };

		SortMembers(FFieldClass.Properties);
		SortMembers(FFieldVariant.Properties);

		// Only where it was found: a guessed slot would label padding or another member as the flags.
		if (MD7::Globals::GOffsets.FField.Flags != -1)
		{
			FField.Properties.push_back(PredefinedMember{
			    .Comment           = "NOT AUTO-GENERATED PROPERTY",
			    .Type              = "int32",
			    .Name              = "ObjFlags",
			    .Offset            = MD7::Globals::GOffsets.FField.Flags,
			    .Size              = sizeof(int32),
			    .ArrayDim          = 0x1,
			    .Alignment         = alignof(int32),
			    .bIsStatic         = false,
			    .bIsZeroSizeMember = false,
			    .bIsBitField       = false,
			    .BitIndex          = 0xFF});
		}

		SortMembers(FField.Properties);


		FProperty.Properties = PropertyMembers;

		/*
		 * FProperty's data can end short of its aligned size, with FBoolProperty's fields in that tail
		 * padding: the bool fields bound the data from above, the known members from below. Derived
		 * members are laid out from this unaligned size, and sizeof still aligns up to Property.SizeOf.
		 */
		if (MD7::Globals::GOffsets.BoolProperty.Base > 0x0 && MD7::Globals::GOffsets.BoolProperty.Base < FProperty.Size)
		{
			int32 KnownMembersEnd = 0x0;
			for (const PredefinedMember& Member : PropertyMembers)
				KnownMembersEnd = std::max(KnownMembersEnd, Member.Offset + Member.Size * Member.ArrayDim);

			FProperty.Size = std::max(KnownMembersEnd, MD7::Globals::GOffsets.BoolProperty.Base);
		}

		FByteProperty.Properties       = BytePropertyMembers;
		FBoolProperty.Properties       = BoolPropertyMembers;
		FObjectPropertyBase.Properties = ObjectPropertyBaseMembers;
		FClassProperty.Properties      = ClassPropertyMembers;
		FStructProperty.Properties     = StructPropertyMembers;
		FArrayProperty.Properties      = ArrayPropertyMembers;
		FDelegateProperty.Properties   = DelegatePropertyMembers;
		FMapProperty.Properties        = MapPropertyMembers;
		FSetProperty.Properties        = SetPropertyMembers;
		FEnumProperty.Properties       = EnumPropertyMembers;
		FFieldPathProperty.Properties  = FieldPathPropertyMembers;
		FOptionalProperty.Properties   = OptionalPropertyMembers;

		/* Init PredefindedStruct::Size **after** sorting the members */
		InitStructSize(FFieldClass);
		InitStructSize(FFieldVariant);

		InitStructSize(FField);

		InitStructSize(FProperty);
		InitStructSize(FByteProperty);
		InitStructSize(FBoolProperty);
		InitStructSize(FObjectPropertyBase);
		InitStructSize(FClassProperty);
		InitStructSize(FStructProperty);
		InitStructSize(FArrayProperty);
		InitStructSize(FDelegateProperty);
		InitStructSize(FMapProperty);
		InitStructSize(FSetProperty);
		InitStructSize(FEnumProperty);
		InitStructSize(FFieldPathProperty);
		InitStructSize(FOptionalProperty);
	}

	/* A native member can sit in a super's trailing padding, where reflection never shows it and the super would be padded over it. */
	for (const auto& [StructIndex, Predefs] : PredefinedMembers)
	{
		const UEStruct Struct = ObjectArray::GetByIndex<UEStruct>(StructIndex);

		for (const PredefinedMember& Member : Predefs.Members)
		{
			if (Member.bIsStatic || Member.bIsZeroSizeMember)
				continue;

			for (UEStruct Super = Struct.GetSuper(); StructManager::TrimSizeForReusedPadding(Super, Member.Offset); Super = Super.GetSuper())
				;
		}
	}
}


void CppGenerator::InitPredefinedFunctions()
{
	const std::string CastFlagsCheckBody = "{\n\treturn (GetClass()->GetCastFlags() & TypeFlags);\n}";

	static auto SortFunctions = [](std::vector<PredefinedFunction>& Functions) -> void
	{
		std::sort(Functions.begin(), Functions.end(), ComparePredefinedFunctions);
	};

	PredefinedElements& UObjectPredefs = PredefinedMembers[ObjectArray::FindClassFast("Object").GetIndex()];

	UObjectPredefs.Functions =
	    {
	        /* static non-inline functions */
	        PredefinedFunction{
	            .CustomComment                 = "Finds a UObject in the global object array by full-name, optionally with ECastFlags to reduce heavy string comparison",
	            .ReturnType                    = "class UObject*",
	            .NameWithParams                = "FindObjectImpl(const std::string& FullName, EClassCastFlags RequiredType = EClassCastFlags::None)",
	            .NameWithParamsWithoutDefaults = "FindObjectImpl(const std::string& FullName, EClassCastFlags RequiredType)",
	            .Body =
	                R"({
	for (int i = 0; i < InSDKUtils::GetGObjects()->Num(); ++i)
	{
		UObject* Object = InSDKUtils::GetObjectByIndex(i);
	
		if (!Object)
			continue;
		
		if (Object->HasTypeFlag(RequiredType) && Object->GetFullName() == FullName)
			return Object;
	}

	return nullptr;
})",
	            .bIsStatic     = true,
	            .bIsConst      = false,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment                 = "Finds a UObject in the global object array by name, optionally with ECastFlags to reduce heavy string comparison",
	            .ReturnType                    = "class UObject*",
	            .NameWithParams                = "FindObjectFastImpl(const std::string& Name, EClassCastFlags RequiredType = EClassCastFlags::None)",
	            .NameWithParamsWithoutDefaults = "FindObjectFastImpl(const std::string& Name, EClassCastFlags RequiredType)",
	            .Body =
	                R"({
	for (int i = 0; i < InSDKUtils::GetGObjects()->Num(); ++i)
	{
		UObject* Object = InSDKUtils::GetObjectByIndex(i);
	
		if (!Object)
			continue;
		
		if (Object->HasTypeFlag(RequiredType) && Object->GetName() == Name)
			return Object;
	}

	return nullptr;
})",
	            .bIsStatic     = true,
	            .bIsConst      = false,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},

	        /* static inline functions */
	        PredefinedFunction{
	            .CustomComment      = "",
	            .CustomTemplateText = "template<typename UEType = UObject>",
	            .ReturnType         = "UEType*",
	            .NameWithParams     = "FindObject(const std::string& Name, EClassCastFlags RequiredType = EClassCastFlags::None)",
	            .Body =
	                R"({
	return static_cast<UEType*>(FindObjectImpl(Name, RequiredType));
})",
	            .bIsStatic     = true,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment      = "",
	            .CustomTemplateText = "template<typename UEType = UObject>",
	            .ReturnType         = "UEType*",
	            .NameWithParams     = "FindObjectFast(const std::string& Name, EClassCastFlags RequiredType = EClassCastFlags::None)",
	            .Body =
	                R"({
	return static_cast<UEType*>(FindObjectFastImpl(Name, RequiredType));
})",
	            .bIsStatic     = true,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "class UClass*",
	            .NameWithParams = "FindClass(const std::string& ClassFullName)",
	            .Body =
	                R"({
	return FindObject<class UClass>(ClassFullName, EClassCastFlags::Class);
})",
	            .bIsStatic     = true,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "class UClass*",
	            .NameWithParams = "FindClassFast(const std::string& ClassName)",
	            .Body =
	                R"({
	return FindObjectFast<class UClass>(ClassName, EClassCastFlags::Class);
}
)",
	            .bIsStatic     = true,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},


	        /* non-static non-inline functions */
	        PredefinedFunction{
	            .CustomComment  = "Retuns the name of this object",
	            .ReturnType     = "std::string",
	            .NameWithParams = "GetName()",
	            .Body =
	                R"({
	return reinterpret_cast<uintptr_t>(this) != 0 ? Name.ToString() : "None";
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "Returns the name of this object in the format 'Class Package.Outer.Object'",
	            .ReturnType     = "std::string",
	            .NameWithParams = "GetFullName()",
	            .Body =
	                R"({
	if (reinterpret_cast<uintptr_t>(this) != 0 && GetClass())
	{
		std::string Temp;

		for (UObject* NextOuter = GetOuter(); NextOuter; NextOuter = NextOuter->GetOuter())
		{
			Temp = NextOuter->GetName() + "." + Temp;
		}

		std::string Name = GetClass()->GetName();
		Name += " ";
		Name += Temp;
		Name += GetName();

		return Name;
	}

	return "None";
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "Checks a UObjects' type by Class",
	            .ReturnType     = "bool",
	            .NameWithParams = "IsA(const class UClass* TypeClass)",
	            .Body =
	                R"({
	return GetClass()->IsSubclassOf(TypeClass);
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "Checks a UObjects' type by Class name",
	            .ReturnType     = "bool",
	            .NameWithParams = "IsA(const class FName& ClassName)",
	            .Body =
	                R"({
	return GetClass()->IsSubclassOf(ClassName);
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "Checks a UObjects' type by TypeFlags",
	            .ReturnType     = "bool",
	            .NameWithParams = "IsA(EClassCastFlags TypeFlags)",
	            .Body           = CastFlagsCheckBody,
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "Checks Class->FunctionFlags for TypeFlags",
	            .ReturnType     = "bool",
	            .NameWithParams = "HasTypeFlag(EClassCastFlags TypeFlags)",
	            .Body           = CastFlagsCheckBody,
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "Checks whether this object is a classes' default-object",
	            .ReturnType     = "bool",
	            .NameWithParams = "IsDefaultObject()",
	            .Body =
	                R"({
	return (GetFlags() & EObjectFlags::ClassDefaultObject);
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},

	        /* non-static inline functions */
	        PredefinedFunction{
	            .CustomComment  = "Unreal Function to process all UFunction-calls",
	            .ReturnType     = "void",
	            .NameWithParams = "ProcessEvent(class UFunction* Function, void* Parms)",
	            .Body           = R"({
	InSDKUtils::CallGameFunction(InSDKUtils::GetVirtualFunction<void(*)(const UObject*, class UFunction*, void*)>(this, Offsets::ProcessEventIdx), this, Function, Parms);
})",
	            .bIsStatic      = false,
	            .bIsConst       = true,
	            .bIsBodyInline  = true,
	            .bIsCtor        = false},
	    };

	UEClass Struct = ObjectArray::FindClassFast("Struct");

	const int32 UStructIdx = Struct ? Struct.GetIndex() : ObjectArray::FindClassFast("struct").GetIndex(); // misspelled on some UE versions.

	PredefinedElements& UStructPredefs = PredefinedMembers[UStructIdx];

	const char* IsStructOfTypeCode =
	    R"({
	if (!Base)
		return false;

	for (const UStruct* Struct = this; Struct; Struct = Struct->GetSuperStruct())
	{
		if (Struct == Base)
			return true;
	}

	return false;
})";

	if (MD7::Globals::GOffsets.UStruct.StructBaseChain != -1)
	{
		IsStructOfTypeCode =
		    R"({
	if (!Base)
		return false;

	const int32 NumParentStructBasesInChainMinusOne = Base->BaseChain.NumStructBasesInChainMinusOne;
	return NumParentStructBasesInChainMinusOne <= BaseChain.NumStructBasesInChainMinusOne && BaseChain.StructBaseChainArray[NumParentStructBasesInChainMinusOne] == &Base->BaseChain;
})";
	}

	UStructPredefs.Functions =
	    {
	        PredefinedFunction{
	            .CustomComment  = "Checks if this class has a certain base",
	            .ReturnType     = "bool",
	            .NameWithParams = "IsSubclassOf(const UStruct* Base)",
	            .Body           = IsStructOfTypeCode,
	            .bIsStatic      = false,
	            .bIsConst       = true,
	            .bIsBodyInline  = false,
	            .bIsCtor        = false},
	        PredefinedFunction{
	            .CustomComment  = "Checks if this class has a certain base",
	            .ReturnType     = "bool",
	            .NameWithParams = "IsSubclassOf(const FName& BaseClassName)",
	            .Body =
	                R"({
	if (BaseClassName.IsNone())
		return false;

	for (const UStruct* Struct = this; Struct; Struct = Struct->GetSuperStruct())
	{
		if (Struct->Name == BaseClassName)
			return true;
	}

	return false;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	    };

	PredefinedElements& UClassPredefs = PredefinedMembers[ObjectArray::FindClassFast("Class").GetIndex()];

	UClassPredefs.Functions =
	    {
	        /* non-static non-inline functions */
	        PredefinedFunction{
	            .CustomComment  = "Gets a UFunction from this UClasses' 'Children' list",
	            .ReturnType     = "class UFunction*",
	            .NameWithParams = "GetFunction(const char* ClassName, const char* FuncName)",
	            .Body =
	                R"({
	for(const UStruct* Clss = this; Clss; Clss = Clss->GetSuperStruct())
	{
		if (Clss->GetName() != ClassName)
			continue;
			
		for (UField* Field = Clss->GetChildren(); Field; Field = Field->Next)
		{
			if(Field->HasTypeFlag(EClassCastFlags::Function) && Field->GetName() == FuncName)
				return static_cast<class UFunction*>(Field);
		}
	}

	return nullptr;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},

	        PredefinedFunction{
	            .CustomComment  = "Gets a UFunction from this UClasses' 'Children' list",
	            .ReturnType     = "class UFunction*",
	            .NameWithParams = "GetFunction(const FName& ClassName, const FName& FuncName)",
	            .Body =
	                R"({
	for (const UStruct* Clss = this; Clss; Clss = Clss->GetSuperStruct())
	{
		if (Clss->Name != ClassName)
			continue;

		for (UField* Field = Clss->GetChildren(); Field; Field = Field->Next)
		{
			if (Field->HasTypeFlag(EClassCastFlags::Function) && Field->Name == FuncName)
				return static_cast<class UFunction*>(Field);
		}
	}

	return nullptr;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},

	        PredefinedFunction{
	            .CustomComment  = "Gets the first UFunction from the UClass inheritance hierarchy",
	            .ReturnType     = "class UFunction*",
	            .NameWithParams = "GetFunction(const FName& FuncName)",
	            .Body =
	                R"({
	for (const UStruct* Clss = this; Clss; Clss = Clss->GetSuperStruct())
	{
		for (UField* Field = Clss->GetChildren(); Field; Field = Field->Next)
		{
			if (Field->HasTypeFlag(EClassCastFlags::Function) && Field->Name == FuncName)
				return static_cast<class UFunction*>(Field);
		}
	}

	return nullptr;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	    };


	PredefinedElements& UEnginePredefs = PredefinedMembers[ObjectArray::FindClassFast("Engine").GetIndex()];

	// Same shape as GetWorldThroughGWorldCode below: a decrypted raw-offset fast path.
	constexpr const char* GetEngineThroughGEngineCode = R"(
	if constexpr (Offsets::GEngine != 0)
		GEngine = reinterpret_cast<UEngine*>(DecryptionUtils::DecryptGEngine(*reinterpret_cast<uintptr_t*>(InSDKUtils::GetImageBase() + Offsets::GEngine)));
)";

	UEnginePredefs.Functions =
	    {
	        /* static non-inline functions */
	        PredefinedFunction{
	            .CustomComment  = "Gets a pointer to a valid UObject of type UEngine",
	            .ReturnType     = "class UEngine*",
	            .NameWithParams = "GetEngine()",
	            .Body =
	                fmt::format(R"({{
	static UEngine* GEngine = nullptr;

	if (GEngine)
		return GEngine;
	{}
	if (!GEngine)
	{{
		/* (Re-)Initialize if GEngine is nullptr */
		for (int i = 0; i < InSDKUtils::GetGObjects()->Num(); i++)
		{{
			UObject* Obj = InSDKUtils::GetObjectByIndex(i);

			if (!Obj)
				continue;

			if (Obj->IsA(UEngine::StaticClass()) && !Obj->IsDefaultObject())
			{{
				GEngine = static_cast<UEngine*>(Obj);
				break;
			}}
		}}
	}}

	return GEngine;
}})",
	                            !MD7::Globals::GSettings.CppGenerator.bForceNoGEngineInSDK ? GetEngineThroughGEngineCode : ""),
	            .bIsStatic     = true,
	            .bIsConst      = false,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	    };


	PredefinedElements& UGameEnginePredefs = PredefinedMembers[ObjectArray::FindClassFast("GameEngine").GetIndex()];

	UGameEnginePredefs.Functions =
	    {
	        /* static non-inline functions */
	        PredefinedFunction{
	            .CustomComment  = "Returns the result of UEngine::GetEngine() without a type-check, might be dangerous",
	            .ReturnType     = "class UGameEngine*",
	            .NameWithParams = "GetEngine()",
	            .Body =
	                R"({
	return static_cast<UGameEngine*>(UEngine::GetEngine());
})",
	            .bIsStatic     = true,
	            .bIsConst      = false,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	    };


	PredefinedElements& UWorldPredefs = PredefinedMembers[ObjectArray::FindClassFast("World").GetIndex()];

	constexpr const char* GetWorldThroughGWorldCode = R"(
	if constexpr (Offsets::GWorld != 0)
	{
		if (UWorld* FromOffset = reinterpret_cast<UWorld*>(DecryptionUtils::DecryptGWorld(*reinterpret_cast<uintptr_t*>(InSDKUtils::GetImageBase() + Offsets::GWorld))))
			return FromOffset;
	}
)";

	UWorldPredefs.Functions =
	    {
	        /* static non-inline functions */
	        PredefinedFunction{
	            .CustomComment  = "Gets a pointer to the current World of the GameViewport",
	            .ReturnType     = "class UWorld*",
	            .NameWithParams = "GetWorld()",
	            .Body =
	                fmt::format(R"({{{}
	if (UEngine* Engine = UEngine::GetEngine())
	{{
		if (!Engine->GameViewport)
			return nullptr;

		return Engine->GameViewport->World;
	}}

	return nullptr;
}})",
	                            !MD7::Globals::GSettings.CppGenerator.bForceNoGWorldInSDK ? GetWorldThroughGWorldCode : ""),
	            .bIsStatic     = true,
	            .bIsConst      = false,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	    };

	UEStruct Vector = ObjectArray::FindObjectFast<UEStruct>("Vector");

	PredefinedElements& FVectorPredefs = PredefinedMembers[Vector.GetIndex()];

	FVectorPredefs.Members.push_back(PredefinedMember{
	    PredefinedMember{
	        .Comment           = "NOT AUTO-GENERATED PROPERTY",
	        .Type              = fmt::format("using UnderlayingType = {}", (InternalSettings::bUseLargeWorldCoordinates ? "double" : "float")),
	        .Name              = "",
	        .Offset            = 0x0,
	        .Size              = 0x08,
	        .ArrayDim          = 0x1,
	        .Alignment         = 0x8,
	        .bIsStatic         = true,
	        .bIsZeroSizeMember = true,
	        .bIsBitField       = false,
	        .BitIndex          = 0xFF,
	    }});

	FVectorPredefs.Functions =
	    {
	        /* constructors */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "constexpr",
	            .NameWithParams = "FVector(UnderlayingType X = 0, UnderlayingType Y = 0, UnderlayingType Z = 0)",
	            .Body =
	                R"(	: X(X), Y(Y), Z(Z)
{
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = true},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "constexpr",
	            .NameWithParams = "FVector(const FVector& other)",
	            .Body =
	                R"(	: X(other.X), Y(other.Y), Z(other.Z)
{
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = true},

	        /* const operators */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector",
	            .NameWithParams = "operator+(const FVector& Other)",
	            .Body =
	                R"({
	return { X + Other.X, Y + Other.Y, Z + Other.Z };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector",
	            .NameWithParams = "operator-(const FVector& Other)",
	            .Body =
	                R"({
	return { X - Other.X, Y - Other.Y, Z - Other.Z };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector",
	            .NameWithParams = "operator*(UnderlayingType Scalar)",
	            .Body =
	                R"({
	return { X * Scalar, Y * Scalar, Z * Scalar };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector",
	            .NameWithParams = "operator*(const FVector& Other)",
	            .Body =
	                R"({
	return { X * Other.X, Y * Other.Y, Z * Other.Z };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector",
	            .NameWithParams = "operator/(UnderlayingType Scalar)",
	            .Body =
	                R"({
	if (Scalar == 0)
		return *this;

	return { X / Scalar, Y / Scalar, Z / Scalar };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector",
	            .NameWithParams = "operator/(const FVector& Other)",
	            .Body =
	                R"({
	if (Other.X == 0 || Other.Y == 0 || Other.Z == 0)
		return *this;

	return { X / Other.X, Y / Other.Y, Z / Other.Z };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "operator==(const FVector& Other)",
	            .Body =
	                R"({
	return X == Other.X && Y == Other.Y && Z == Other.Z;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "operator!=(const FVector& Other)",
	            .Body =
	                R"({
	return X != Other.X || Y != Other.Y || Z != Other.Z;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},

	        /* Non-const operators */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector&",
	            .NameWithParams = "operator=(const FVector& other)",
	            .Body =
	                R"({
	X = other.X;
	Y = other.Y;
	Z = other.Z;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector&",
	            .NameWithParams = "operator+=(const FVector& Other)",
	            .Body =
	                R"({
	*this = *this + Other;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector&",
	            .NameWithParams = "operator-=(const FVector& Other)",
	            .Body =
	                R"({
	*this = *this - Other;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector&",
	            .NameWithParams = "operator*=(UnderlayingType Scalar)",
	            .Body =
	                R"({
	*this = *this * Scalar;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector&",
	            .NameWithParams = "operator*=(const FVector& Other)",
	            .Body =
	                R"({
	*this = *this * Other;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector&",
	            .NameWithParams = "operator/=(UnderlayingType Scalar)",
	            .Body =
	                R"({
	*this = *this / Scalar;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector&",
	            .NameWithParams = "operator/=(const FVector& Other)",
	            .Body =
	                R"({
	*this = *this / Other;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},

	        /* Const functions */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "IsZero()",
	            .Body =
	                R"({
	return X == 0 && Y == 0 && Z == 0;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "UnderlayingType",
	            .NameWithParams = "Dot(const FVector& Other)",
	            .Body =
	                R"({
	return (X * Other.X) + (Y * Other.Y) + (Z * Other.Z);
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "UnderlayingType",
	            .NameWithParams = "Magnitude()",
	            .Body =
	                R"({
	return std::sqrt((X * X) + (Y * Y) + (Z * Z));
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector",
	            .NameWithParams = "GetNormalized()",
	            .Body =
	                R"({
	return *this / Magnitude();
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "UnderlayingType",
	            .NameWithParams = "GetDistanceTo(const FVector& Other)",
	            .Body =
	                R"({
	FVector DiffVector = Other - *this;

	return DiffVector.Magnitude();
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "UnderlayingType",
	            .NameWithParams = "GetDistanceToInMeters(const FVector& Other)",
	            .Body =
	                R"({
	return GetDistanceTo(Other) * static_cast<UnderlayingType>(0.01);
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},


	        /* Non-const functions */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector&",
	            .NameWithParams = "Normalize()",
	            .Body =
	                R"({
	*this /= Magnitude();

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	    };

	UEStruct Vector2D = ObjectArray::FindObjectFast<UEStruct>("Vector2D");

	PredefinedElements& FVector2DPredefs = PredefinedMembers[Vector2D.GetIndex()];
	FVector2DPredefs.Members.push_back(PredefinedMember{
	    PredefinedMember{
	        .Comment           = "NOT AUTO-GENERATED PROPERTY",
	        .Type              = fmt::format("using UnderlayingType = {}", (InternalSettings::bUseLargeWorldCoordinates ? "double" : "float")),
	        .Name              = "",
	        .Offset            = 0x0,
	        .Size              = 0x08,
	        .ArrayDim          = 0x1,
	        .Alignment         = 0x8,
	        .bIsStatic         = true,
	        .bIsZeroSizeMember = true,
	        .bIsBitField       = false,
	        .BitIndex          = 0xFF,
	    }});

	FVector2DPredefs.Functions =
	    {
	        /* constructors */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "constexpr",
	            .NameWithParams = "FVector2D(UnderlayingType X = 0, UnderlayingType Y = 0)",
	            .Body =
	                R"(	: X(X), Y(Y)
{
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = true},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "constexpr",
	            .NameWithParams = "FVector2D(const FVector2D& other)",
	            .Body =
	                R"(	: X(other.X), Y(other.Y)
{
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = true},

	        /* const operators */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D",
	            .NameWithParams = "operator+(const FVector2D& Other)",
	            .Body =
	                R"({
	return { X + Other.X, Y + Other.Y };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D",
	            .NameWithParams = "operator-(const FVector2D& Other)",
	            .Body =
	                R"({
	return { X - Other.X, Y - Other.Y  };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D",
	            .NameWithParams = "operator*(UnderlayingType Scalar)",
	            .Body =
	                R"({
	return { X * Scalar, Y * Scalar };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D",
	            .NameWithParams = "operator*(const FVector2D& Other)",
	            .Body =
	                R"({
	return { X * Other.X, Y * Other.Y };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D",
	            .NameWithParams = "operator/(UnderlayingType Scalar)",
	            .Body =
	                R"({
	if (Scalar == 0)
		return *this;

	return { X / Scalar, Y / Scalar };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D",
	            .NameWithParams = "operator/(const FVector2D& Other)",
	            .Body =
	                R"({
	if (Other.X == 0 || Other.Y == 0)
		return *this;

	return { X / Other.X, Y / Other.Y };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "operator==(const FVector2D& Other)",
	            .Body =
	                R"({
	return X == Other.X && Y == Other.Y;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "operator!=(const FVector2D& Other)",
	            .Body =
	                R"({
	return X != Other.X || Y != Other.Y;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},

	        /* Non-const operators */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D&",
	            .NameWithParams = "operator=(const FVector2D& other)",
	            .Body =
	                R"({
	X = other.X;
	Y = other.Y;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D&",
	            .NameWithParams = "operator+=(const FVector2D& Other)",
	            .Body =
	                R"({
	*this = *this + Other;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D&",
	            .NameWithParams = "operator-=(const FVector2D& Other)",
	            .Body =
	                R"({
	*this = *this - Other;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D&",
	            .NameWithParams = "operator*=(UnderlayingType Scalar)",
	            .Body =
	                R"({
	*this = *this * Scalar;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D&",
	            .NameWithParams = "operator*=(const FVector2D& Other)",
	            .Body =
	                R"({
	*this = *this * Other;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D&",
	            .NameWithParams = "operator/=(UnderlayingType Scalar)",
	            .Body =
	                R"({
	*this = *this / Scalar;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D&",
	            .NameWithParams = "operator/=(const FVector2D& Other)",
	            .Body =
	                R"({
	*this = *this / Other;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},

	        /* Const functions */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "IsZero()",
	            .Body =
	                R"({
	return X == 0 && Y == 0;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "UnderlayingType",
	            .NameWithParams = "Dot(const FVector2D& Other)",
	            .Body =
	                R"({
	return (X * Other.X) + (Y * Other.Y);
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "UnderlayingType",
	            .NameWithParams = "Magnitude()",
	            .Body =
	                R"({
	return std::sqrt((X * X) + (Y * Y));
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D",
	            .NameWithParams = "GetNormalized()",
	            .Body =
	                R"({
	return *this / Magnitude();
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "UnderlayingType",
	            .NameWithParams = "GetDistanceTo(const FVector2D& Other)",
	            .Body =
	                R"({
	FVector2D DiffVector = Other - *this;

	return DiffVector.Magnitude();
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},


	        /* Non-const functions */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FVector2D&",
	            .NameWithParams = "Normalize()",
	            .Body =
	                R"({
	*this /= Magnitude();

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	    };

	UEStruct Rotator = ObjectArray::FindObjectFast<UEStruct>("Rotator");

	PredefinedElements& FRotatorPredefs = PredefinedMembers[Rotator.GetIndex()];

	FRotatorPredefs.Members.push_back(PredefinedMember{
	    PredefinedMember{
	        .Comment           = "NOT AUTO-GENERATED PROPERTY",
	        .Type              = fmt::format("using UnderlayingType = {}", (InternalSettings::bUseLargeWorldCoordinates ? "double" : "float")),
	        .Name              = "",
	        .Offset            = 0x0,
	        .Size              = 0x08,
	        .ArrayDim          = 0x1,
	        .Alignment         = 0x8,
	        .bIsStatic         = true,
	        .bIsZeroSizeMember = true,
	        .bIsBitField       = false,
	        .BitIndex          = 0xFF,
	    }});

	FRotatorPredefs.Functions =
	    {
	        /* constructors */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "constexpr",
	            .NameWithParams = "FRotator(UnderlayingType Pitch = 0, UnderlayingType Yaw = 0, UnderlayingType Roll = 0)",
	            .Body =
	                R"(	: Pitch(Pitch), Yaw(Yaw), Roll(Roll)
{
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = true},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "constexpr",
	            .NameWithParams = "FRotator(const FRotator& other)",
	            .Body =
	                R"(	: Pitch(other.Pitch), Yaw(other.Yaw), Roll(other.Roll)
{
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = true},

	        /* static functions */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "UnderlayingType",
	            .NameWithParams = "ClampAxis(UnderlayingType Angle)",
	            .Body =
	                R"({
	Angle = std::fmod(Angle, static_cast<UnderlayingType>(360));
	if (Angle < static_cast<UnderlayingType>(0))
		Angle += static_cast<UnderlayingType>(360);

	return Angle;
})",
	            .bIsStatic     = true,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "UnderlayingType",
	            .NameWithParams = "NormalizeAxis(UnderlayingType Angle)",
	            .Body =
	                R"({
	Angle = ClampAxis(Angle);
	if (Angle > static_cast<UnderlayingType>(180))
		Angle -= static_cast<UnderlayingType>(360);

	return Angle;
})",
	            .bIsStatic     = true,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},

	        /* const operators */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator",
	            .NameWithParams = "operator+(const FRotator& Other)",
	            .Body =
	                R"({
	return { Pitch + Other.Pitch, Yaw + Other.Yaw, Roll + Other.Roll };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator",
	            .NameWithParams = "operator-(const FRotator& Other)",
	            .Body =
	                R"({
	return { Pitch - Other.Pitch, Yaw - Other.Yaw, Roll - Other.Roll };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator",
	            .NameWithParams = "operator*(UnderlayingType Scalar)",
	            .Body =
	                R"({
	return { Pitch * Scalar, Yaw * Scalar, Roll * Scalar };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator",
	            .NameWithParams = "operator*(const FRotator& Other)",
	            .Body =
	                R"({
	return { Pitch * Other.Pitch, Yaw * Other.Yaw, Roll * Other.Roll };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator",
	            .NameWithParams = "operator/(UnderlayingType Scalar)",
	            .Body =
	                R"({
	if (Scalar == 0)
		return *this;

	return { Pitch / Scalar, Yaw / Scalar, Roll / Scalar };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator",
	            .NameWithParams = "operator/(const FRotator& Other)",
	            .Body =
	                R"({
	if (Other.Pitch == 0 || Other.Yaw == 0 || Other.Roll == 0)
		return *this;

	return { Pitch / Other.Pitch, Yaw / Other.Yaw, Roll / Other.Roll };
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "operator==(const FRotator& Other)",
	            .Body =
	                R"({
	return Pitch == Other.Pitch && Yaw == Other.Yaw && Roll == Other.Roll;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "operator!=(const FRotator& Other)",
	            .Body =
	                R"({
	return Pitch != Other.Pitch || Yaw != Other.Yaw || Roll != Other.Roll;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},

	        /* Non-const operators */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator&",
	            .NameWithParams = "operator=(const FRotator& other)",
	            .Body =
	                R"({
	Pitch = other.Pitch;
	Yaw = other.Yaw;
	Roll = other.Roll;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator&",
	            .NameWithParams = "operator+=(const FRotator& Other)",
	            .Body =
	                R"({
	*this = *this + Other;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator&",
	            .NameWithParams = "operator-=(const FRotator& Other)",
	            .Body =
	                R"({
	*this = *this - Other;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator&",
	            .NameWithParams = "operator*=(UnderlayingType Scalar)",
	            .Body =
	                R"({
	*this = *this * Scalar;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator&",
	            .NameWithParams = "operator*=(const FRotator& Other)",
	            .Body =
	                R"({
	*this = *this * Other;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator&",
	            .NameWithParams = "operator/=(UnderlayingType Scalar)",
	            .Body =
	                R"({
	*this = *this / Scalar;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator&",
	            .NameWithParams = "operator/=(const FRotator& Other)",
	            .Body =
	                R"({
	*this = *this / Other;

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},

	        /* Const functions */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator",
	            .NameWithParams = "GetNormalized()",
	            .Body =
	                R"({
	FRotator rotator = *this;
	rotator.Normalize();

	return rotator;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "IsZero()",
	            .Body =
	                R"({
	return ClampAxis(Pitch) == 0 && ClampAxis(Yaw) == 0 && ClampAxis(Roll) == 0;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},

	        /* Non-const functions */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator&",
	            .NameWithParams = "Normalize()",
	            .Body =
	                R"({
	Pitch = NormalizeAxis(Pitch);
	Yaw = NormalizeAxis(Yaw);
	Roll = NormalizeAxis(Roll);

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "FRotator&",
	            .NameWithParams = "Clamp()",
	            .Body =
	                R"({
	Pitch = ClampAxis(Pitch);
	Yaw = ClampAxis(Yaw);
	Roll = ClampAxis(Roll);

	return *this;
})",
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	    };

	SortFunctions(UObjectPredefs.Functions);
	SortFunctions(UClassPredefs.Functions);
	SortFunctions(UEnginePredefs.Functions);
	SortFunctions(UGameEnginePredefs.Functions);
	SortFunctions(UWorldPredefs.Functions);
	SortFunctions(FVectorPredefs.Functions);
	SortFunctions(FVector2DPredefs.Functions);
	SortFunctions(FRotatorPredefs.Functions);
}


void CppGenerator::GenerateBasicFiles(StreamType& BasicHpp, StreamType& BasicCpp, StreamType& AssertionsFile)
{
	const auto& CppSettings = MD7::Globals::GSettings.CppGenerator;

	static auto SortMembers = [](std::vector<PredefinedMember>& Members) -> void
	{
		std::sort(Members.begin(), Members.end(), ComparePredefinedMembers);
	};

	/* An offset of -1 marks a layout field that was never located, so it contributes nothing to the
	   struct's size. Feeding it to std::max unguarded is not harmless: '-1 + sizeof(int32)' is a
	   positive number that passes for a real end offset. */
	static auto FieldEnd = [](int32 Offset, int32 Size) -> int32
	{
		return Offset == -1 ? 0x0 : Offset + Size;
	};

	const std::string SDKMacroDefinitions = fmt::format(R"(

/*
* Macros for opening and closing namespaces, in order to allow to remove the SDK namespace when importing the SDK into IDA.
*
* In IDA under "Options>Compiler" set "SourceParser" to "clang" and add the following arguments 
* 
*	-std=c++20 -Wno-invalid-offsetof -Wno-c++11-narrowing -D IMPORT_CPP_SDK_INTO_IDA=1 
* 
* Omit the '-D IMPORT_CPP_SDK_INTO_IDA=1' if you want to keep the SDK namespace in IDA
*/
#ifndef IMPORT_CPP_SDK_INTO_IDA
	#define SDK_NAMESPACE_NAME {}
	#define SDK_NAMESPACE_START namespace SDK_NAMESPACE_NAME {{
	#define SDK_NAMESPACE_END }}
	#define SDK_ALIGN(x) alignas(x)
#else
	#define SDK_NAMESPACE_NAME
	#define SDK_NAMESPACE_START
	#define SDK_NAMESPACE_END
	#define SDK_ALIGN(x)
#endif

#define SDK_PARAM_NAMESPACE_START namespace {} {{
#define SDK_PARAM_NAMESPACE_END }}

)",
	                                                    MD7::Globals::GSettings.CppGenerator.SDKNamespaceName,
	                                                    CppSettings.ParamNamespaceName);

	const std::string CustomIncludes = fmt::format(R"(#define VC_EXTRALEAN
#define WIN32_LEAN_AND_MEAN
{}
#include <string>
#include <functional>
#include <type_traits>
)",
	                                               (!MD7::Globals::GSettings.CppGenerator.SDKNamespaceName.empty() ? SDKMacroDefinitions : ""));

	WriteFileHead(BasicHpp, nullptr, EFileType::BasicHpp, "Basic file containing structs required by the SDK", CustomIncludes);
	/* Headers the default GetImageBase body needs, kept out of Basic.hpp so an SDK with a user-supplied
	   GetImageBase still pulls in nothing platform-specific. At global scope: Basic.cpp's body sits in the SDK namespace. */
	constexpr const char* BasicCppPlatformIncludes = R"(#include <cstdint>
#include <cstring>

#if defined(__APPLE__)
	#include <mach-o/dyld.h>
#else
	#include <link.h>
#endif
)";

	WriteFileHead(BasicCpp, nullptr, EFileType::BasicCpp, "Basic file containing function-implementations from Basic.hpp", BasicCppPlatformIncludes + MD7::Globals::GSettings.CppGenerator.BasicCppIncludes);

	BasicHpp << R"(
// Forward declarations because in-line forward declarations make the compiler think 'GetStaticClass()' is a class template
class UClass;
class UObject;
class UFunction;
class UScriptStruct;
class FName;
class TUObjectArray;
struct FUObjectItem;

// Specialized per type that keeps hooked fields private, so its layout assertions may name them.
template<typename T>
struct TLayoutAsserts;
)";

	/* use namespace of UnrealContainers */
	BasicHpp <<
	    R"(
#ifndef IMPORT_CPP_SDK_INTO_IDA
using namespace UC;
#endif // IMPORT_CPP_SDK_INTO_IDA
)";

	BasicHpp << "\n#include \"../NameCollisions.inl\"\n";
	/* Offsets and disclaimer */
	BasicHpp << fmt::format(R"(
namespace Offsets
{{
	constexpr uintptr_t GObjects       = 0x{:08X};
	constexpr uintptr_t GNames         = 0x{:08X};
	// If 0 or bForceNoGEngineInSDK is true, GetEngine() will fall back to find GEngine via GObjects scan at runtime.
	constexpr uintptr_t GEngine        = 0x{:08X};
	// If 0 or bForceNoGWorldInSDK is true, GetWorld() will fall back to find GWorld via Engine->GameViewport->World at runtime.
	constexpr uintptr_t GWorld         = 0x{:08X};
	constexpr uintptr_t ProcessEvent   = 0x{:08X};
	constexpr int32 ProcessEventIdx    = 0x{:08X};
}}
)",
	                        MD7::Globals::GInSDKOffsets.Statics.GObjects,
	                        MD7::Globals::GInSDKOffsets.Statics.GNames,
	                        MD7::Globals::GInSDKOffsets.Statics.GEngine,
	                        MD7::Globals::GInSDKOffsets.Statics.GWorld,
	                        MD7::Globals::GInSDKOffsets.Statics.PEOffset,
	                        MD7::Globals::GInSDKOffsets.Statics.PEIndex);

	/* Engine build info, as detected. TCharSize is the width of one TCHAR in the target, which the
	   name-reading helpers below depend on; it is measured from the target, not assumed from the
	   engine version, because forks change it independently. */
	BasicHpp << fmt::format(R"(
namespace EngineInfo
{{
	static constexpr int32 EngineMajor = {};
	static constexpr int32 EngineMinor = {};
	static constexpr int32 EnginePatch = {};

	/* Full version as the engine formats it. Empty when detection could not find it. */
	static constexpr const char* EngineVersion = "{}";

	/* sizeof(TCHAR) in the target: 2 for char16_t, 4 for a 4-byte wchar_t. */
	static constexpr int32 TCharSize = {};

	/* The module every Offsets::* value is measured against. GetImageBase() looks this name up at
	   runtime; change it if the library is renamed. */
	static constexpr const char* UnrealModuleName = "{}";
}}
)",
	                        InternalSettings::EngineMajor,
	                        InternalSettings::EngineMinor,
	                        InternalSettings::EnginePatch,
	                        InternalSettings::EngineVersionString,
	                        InternalSettings::bUseChar16String ? 2 : 4,
	                        InternalSettings::UnrealModuleFileName);


	/* NAME_SIZE, the engine's own bound on a name character buffer. Shared by the default name
	   accessor bodies below, by FNameEntry and by FStringData. FNameEntry declares its String as
	   plain char because the buffer is a read window onto a packed, variable-length record -- pool
	   entries are not NUL-terminated, so the length comes from Header -- and the wide form is
	   reached by casting. */
	constexpr int32 NameBufferSize = 0x400;

	// Start Namespace 'InSDKUtils'
	BasicHpp <<
	    R"(
namespace InSDKUtils
{
)";


	/* Custom 'GetImageBase' function */
	BasicHpp << "\tuintptr_t GetImageBase();\n\n";

	/* Custom 'GetGNames' function */
	BasicHpp << "\tuintptr_t GetGNames();\n\n";

	/* Custom 'GetGObject' function */
	BasicHpp << "\tTUObjectArray* GetGObjects();\n\n";

	/* Custom 'GetNameByIndex' function */
	BasicHpp << "\tstd::string GetNameByIndex(int32 Index);\n\n";

	/* Custom 'GetObjectByIndex' function */
	BasicHpp << "\tUObject* GetObjectByIndex(int32 Index);\n\n";

	/* Custom 'GetObjectItemByIndex' function */
	BasicHpp << "\tconst FUObjectItem* GetObjectItemByIndex(int32 Index);\n\n";

	/* Module-name matching, used by the default GetImageBase body. */
	BasicHpp << R"(	/* True when Path's filename is EngineInfo::UnrealModuleName. A plain suffix test would also
	   accept "notlibUE4.so", so a separator is required before the name. */
	bool PathEndsWithModuleName(const char* Path);

)";

	/* Width-aware string decoder used by the default GetNameByIndex body. */
	BasicHpp << R"(	/* Decodes NumChars characters at CharSize bytes each into UTF-8. CharSize is 1 for an ANSI
	   name and EngineInfo::TCharSize for a wide one; UTF-16 surrogate pairs are joined, and a
	   lone surrogate or an out-of-range code point is replaced rather than emitted raw. Pass
	   bStopAtNul for a NUL-terminated buffer, where NumChars is only an upper bound. */
	std::string DecodeNameString(const void* Data, int32 NumChars, int32 CharSize, bool bStopAtNul);

)";

	/* GetVirtualFunction(const void* ObjectInstance, int32 Index) function */
	BasicHpp << R"(	template<typename FuncType>
	inline FuncType GetVirtualFunction(const void* ObjectInstance, int32 Index)
	{
		void** VTable = *reinterpret_cast<void***>(const_cast<void*>(ObjectInstance));

		return reinterpret_cast<FuncType>(VTable[Index]);
	}
)";

	// Customizable part of Cpp code to allow for a custom 'CallGameFunction' function
	BasicHpp << CppSettings.InSDKUtils.CallGameFunction;

	BasicHpp << "}\n\n";
	// End Namespace 'InSDKUtils'

	// Generated-SDK counterpart to MD7::Globals::GDecryptCallbacks; defaults are identity/no-op.
	BasicHpp << R"(namespace DecryptionUtils
{
	uintptr_t DecryptGNames(uintptr_t NamesPtr);
	uintptr_t DecryptGObjects(uintptr_t ObjectsPtr);
	uintptr_t DecryptGEngine(uintptr_t EnginePtr);
	uintptr_t DecryptGWorld(uintptr_t WorldPtr);
	uintptr_t DecryptFNameChunk(uintptr_t ChunkAddr, int32 ChunkIndex);
	uintptr_t DecryptFNameEntry(uintptr_t EntryAddr, int32 EntryIndex);
	uintptr_t DecryptFNameStringAddr(uintptr_t StringAddr);
	uintptr_t DecryptObjectsChunk(uintptr_t ChunkAddr, int32 ChunkIndex);
	void DecryptFNameUTF8(char* Data, int32 Len);
	void DecryptFNameUTF16(char16_t* Data, int32 Len);
	void DecryptFNameUTF32(char32_t* Data, int32 Len);
}

)";

	/* The name match the default GetImageBase body needs; its headers are in BasicCppPlatformIncludes. */
	BasicCpp << R"(
bool InSDKUtils::PathEndsWithModuleName(const char* Path)
{
	if (!Path)
		return false;

	const size_t PathLen = std::strlen(Path);
	const size_t NameLen = std::strlen(EngineInfo::UnrealModuleName);

	if (NameLen == 0 || PathLen < NameLen)
		return false;

	if (std::strcmp(Path + (PathLen - NameLen), EngineInfo::UnrealModuleName) != 0)
		return false;

	return PathLen == NameLen || Path[PathLen - NameLen - 1] == '/';
}

)";

	/* Default 'GetImageBase' body. Every Offsets::* value is relative to ModuleInfo::GetBase() as the
	   dumper saw it, and the two platforms define that differently: on Android it is the module's
	   load base, on iOS the image's ASLR slide (offsets there are un-slid VAs). Each branch returns
	   the one its own platform's dump was measured against. */
	const std::string DefaultGetImageBaseBody =
	    R"({
	/* Resolved once: the module cannot move, and the lookup walks every loaded image. */
	static uintptr_t Cached = 0;

	if (Cached)
		return Cached;

#if defined(__APPLE__)
	for (uint32_t i = 0; i < _dyld_image_count(); i++)
	{
		const char* Name = _dyld_get_image_name(i);

		if (!Name || !InSDKUtils::PathEndsWithModuleName(Name))
			continue;

		/* The slide, not the header address: offsets in this SDK are un-slid virtual addresses. */
		Cached = static_cast<uintptr_t>(_dyld_get_image_vmaddr_slide(i));
		return Cached;
	}
#else
	dl_iterate_phdr(
	    [](struct dl_phdr_info* Info, size_t, void* Out) -> int
	    {
		    if (!Info->dlpi_name || !InSDKUtils::PathEndsWithModuleName(Info->dlpi_name))
			    return 0;

		    /* dlpi_addr is the load bias; the base offsets are measured from is the lowest mapped
		       address, which is the bias plus the smallest PT_LOAD vaddr. They are equal whenever
		       the first PT_LOAD sits at 0, which is usual but not guaranteed. */
		    uintptr_t Lowest = UINTPTR_MAX;

		    for (uint16_t p = 0; p < Info->dlpi_phnum; p++)
		    {
			    if (Info->dlpi_phdr[p].p_type == PT_LOAD && Info->dlpi_phdr[p].p_vaddr < Lowest)
				    Lowest = Info->dlpi_phdr[p].p_vaddr;
		    }

		    *static_cast<uintptr_t*>(Out) = static_cast<uintptr_t>(Info->dlpi_addr) + (Lowest == UINTPTR_MAX ? 0 : Lowest);
		    return 1;
	    },
	    &Cached);
#endif

	return Cached;
}
)";

	/* Custom 'GetImageBase' function */
	BasicCpp << fmt::format(R"(uintptr_t InSDKUtils::GetImageBase()
{})",
	                        MD7::Globals::GSettings.CppGenerator.InSDKUtils.GetImageBaseFuncBody.empty() ? DefaultGetImageBaseBody : MD7::Globals::GSettings.CppGenerator.InSDKUtils.GetImageBaseFuncBody);

	BasicCpp << "\n";

	/* The name decoder. The character count is clamped to NAME_SIZE before the loop starts, so a
	   corrupt length cannot walk past the entry's buffer. */
	BasicCpp << fmt::format(R"(
static void AppendAsUtf8(std::string& Out, uint32 CodePoint)
{{
	/* Lone surrogates and anything past the Unicode maximum are not encodable. */
	if (CodePoint > 0x10FFFF || (CodePoint >= 0xD800 && CodePoint <= 0xDFFF))
		CodePoint = 0xFFFD;

	if (CodePoint < 0x80)
	{{
		Out += static_cast<char>(CodePoint);
	}}
	else if (CodePoint < 0x800)
	{{
		Out += static_cast<char>(0xC0 | (CodePoint >> 6));
		Out += static_cast<char>(0x80 | (CodePoint & 0x3F));
	}}
	else if (CodePoint < 0x10000)
	{{
		Out += static_cast<char>(0xE0 | (CodePoint >> 12));
		Out += static_cast<char>(0x80 | ((CodePoint >> 6) & 0x3F));
		Out += static_cast<char>(0x80 | (CodePoint & 0x3F));
	}}
	else
	{{
		Out += static_cast<char>(0xF0 | (CodePoint >> 18));
		Out += static_cast<char>(0x80 | ((CodePoint >> 12) & 0x3F));
		Out += static_cast<char>(0x80 | ((CodePoint >> 6) & 0x3F));
		Out += static_cast<char>(0x80 | (CodePoint & 0x3F));
	}}
}}

std::string InSDKUtils::DecodeNameString(const void* Data, int32 NumChars, int32 CharSize, bool bStopAtNul)
{{
	if (!Data || NumChars <= 0)
		return "";

	if (CharSize != 1 && CharSize != 2 && CharSize != 4)
		return "";

	/* NAME_SIZE is the engine's own bound on a name, so a larger count is corrupt rather than big. */
	if (NumChars > 0x{:X})
		NumChars = 0x{:X};

	const uint8* Bytes = reinterpret_cast<const uint8*>(Data);

	std::string Out;
	Out.reserve(static_cast<size_t>(NumChars));

	for (int32 i = 0; i < NumChars; i++)
	{{
		uint32 CodePoint = 0;

		/* Assembled byte by byte rather than loaded through a uint16/uint32 pointer: a packed pool
		   entry can place String at an odd offset, and an unaligned load there is undefined. */
		if (CharSize == 1)
			CodePoint = Bytes[i];
		else if (CharSize == 2)
			CodePoint = static_cast<uint32>(Bytes[i * 2]) | (static_cast<uint32>(Bytes[(i * 2) + 1]) << 8);
		else
			CodePoint = static_cast<uint32>(Bytes[i * 4]) | (static_cast<uint32>(Bytes[(i * 4) + 1]) << 8) | (static_cast<uint32>(Bytes[(i * 4) + 2]) << 16) | (static_cast<uint32>(Bytes[(i * 4) + 3]) << 24);

		if (CodePoint == 0 && bStopAtNul)
			break;

		/* A UTF-16 high surrogate carries its code point jointly with the low one that follows. */
		if (CharSize == 2 && CodePoint >= 0xD800 && CodePoint <= 0xDBFF && (i + 1) < NumChars)
		{{
			const uint32 Low = static_cast<uint32>(Bytes[(i + 1) * 2]) | (static_cast<uint32>(Bytes[((i + 1) * 2) + 1]) << 8);

			if (Low >= 0xDC00 && Low <= 0xDFFF)
			{{
				CodePoint = 0x10000 + ((CodePoint - 0xD800) << 10) + (Low - 0xDC00);
				i++;
			}}
		}}

		AppendAsUtf8(Out, CodePoint);
	}}

	return Out;
}}
)",
	                        NameBufferSize,
	                        NameBufferSize);

	BasicCpp << "\n";

	// DecryptionUtils definitions; defaults are identity/no-op.
	const auto& CppDecryptSettings = CppSettings.DecryptionUtils;

	BasicCpp << fmt::format(R"(uintptr_t DecryptionUtils::DecryptGNames(uintptr_t NamesPtr)
{})",
	                        CppDecryptSettings.DecryptGNamesFuncBody.empty() ? "{\n\treturn NamesPtr;\n}\n" : CppDecryptSettings.DecryptGNamesFuncBody);

	BasicCpp << "\n";

	BasicCpp << fmt::format(R"(uintptr_t DecryptionUtils::DecryptGObjects(uintptr_t ObjectsPtr)
{})",
	                        CppDecryptSettings.DecryptGObjectsFuncBody.empty() ? "{\n\treturn ObjectsPtr;\n}\n" : CppDecryptSettings.DecryptGObjectsFuncBody);

	BasicCpp << "\n";

	BasicCpp << fmt::format(R"(uintptr_t DecryptionUtils::DecryptGEngine(uintptr_t EnginePtr)
{})",
	                        CppDecryptSettings.DecryptGEngineFuncBody.empty() ? "{\n\treturn EnginePtr;\n}\n" : CppDecryptSettings.DecryptGEngineFuncBody);

	BasicCpp << "\n";

	BasicCpp << fmt::format(R"(uintptr_t DecryptionUtils::DecryptGWorld(uintptr_t WorldPtr)
{})",
	                        CppDecryptSettings.DecryptGWorldFuncBody.empty() ? "{\n\treturn WorldPtr;\n}\n" : CppDecryptSettings.DecryptGWorldFuncBody);

	BasicCpp << "\n";

	BasicCpp << fmt::format(R"(uintptr_t DecryptionUtils::DecryptFNameChunk(uintptr_t ChunkAddr, int32 ChunkIndex)
{})",
	                        CppDecryptSettings.DecryptFNameChunkFuncBody.empty() ? "{\n\treturn ChunkAddr;\n}\n" : CppDecryptSettings.DecryptFNameChunkFuncBody);

	BasicCpp << "\n";

	BasicCpp << fmt::format(R"(uintptr_t DecryptionUtils::DecryptFNameEntry(uintptr_t EntryAddr, int32 EntryIndex)
{})",
	                        CppDecryptSettings.DecryptFNameEntryFuncBody.empty() ? "{\n\treturn EntryAddr;\n}\n" : CppDecryptSettings.DecryptFNameEntryFuncBody);

	BasicCpp << "\n";

	BasicCpp << fmt::format(R"(uintptr_t DecryptionUtils::DecryptFNameStringAddr(uintptr_t StringAddr)
{})",
	                        CppDecryptSettings.DecryptFNameStringAddrFuncBody.empty() ? "{\n\treturn StringAddr;\n}\n" : CppDecryptSettings.DecryptFNameStringAddrFuncBody);

	BasicCpp << "\n";

	BasicCpp << fmt::format(R"(uintptr_t DecryptionUtils::DecryptObjectsChunk(uintptr_t ChunkAddr, int32 ChunkIndex)
{})",
	                        CppDecryptSettings.DecryptObjectsChunkFuncBody.empty() ? "{\n\treturn ChunkAddr;\n}\n" : CppDecryptSettings.DecryptObjectsChunkFuncBody);

	BasicCpp << "\n";

	BasicCpp << fmt::format(R"(void DecryptionUtils::DecryptFNameUTF8(char* Data, int32 Len)
{})",
	                        CppDecryptSettings.DecryptFNameUTF8FuncBody.empty() ? "{\n}\n" : CppDecryptSettings.DecryptFNameUTF8FuncBody);

	BasicCpp << "\n";

	BasicCpp << fmt::format(R"(void DecryptionUtils::DecryptFNameUTF16(char16_t* Data, int32 Len)
{})",
	                        CppDecryptSettings.DecryptFNameUTF16FuncBody.empty() ? "{\n}\n" : CppDecryptSettings.DecryptFNameUTF16FuncBody);

	BasicCpp << "\n";

	BasicCpp << fmt::format(R"(void DecryptionUtils::DecryptFNameUTF32(char32_t* Data, int32 Len)
{})",
	                        CppDecryptSettings.DecryptFNameUTF32FuncBody.empty() ? "{\n}\n" : CppDecryptSettings.DecryptFNameUTF32FuncBody);

	BasicCpp << "\n";

	// Default bodies; decrypt before the pointer/direct deref, matching MD7::Globals::GDecryptCallbacks.Statics.
	const std::string DefaultGetGNamesBody = fmt::format(R"({{
	/* Offsets::GNames {}. Change this if the game resolves GNames some other way. */
	const uintptr_t Base = GetImageBase();

	if (!Base)
		return 0;

	const uintptr_t RawCandidate = Base + Offsets::GNames;
	const uintptr_t Decrypted    = DecryptionUtils::DecryptGNames(RawCandidate);

	return {};
}}
)",
	                                                     InternalSettings::bIsGNamesPointer ? "holds a pointer to the names container" : "is the names container itself",
	                                                     InternalSettings::bIsGNamesPointer
	                                                         ? R"(*reinterpret_cast<uintptr_t*>(Decrypted))"
	                                                         : R"(Decrypted)");

	const std::string DefaultGetGObjectsBody = fmt::format(R"({{
	/* Offsets::GObjects {}. Change this if the game resolves GObjects some other way. */
	const uintptr_t Base = GetImageBase();

	if (!Base)
		return nullptr;

	const uintptr_t RawCandidate = Base + Offsets::GObjects;
	const uintptr_t Decrypted    = DecryptionUtils::DecryptGObjects(RawCandidate);

	return reinterpret_cast<TUObjectArray*>({});
}}
)",
	                                                       InternalSettings::bIsGObjectsPointer ? "holds a pointer to the object array" : "is the object array itself",
	                                                       InternalSettings::bIsGObjectsPointer
	                                                           ? R"(*reinterpret_cast<uintptr_t*>(Decrypted))"
	                                                           : R"(Decrypted)");

	/* A fixed array indexes straight into one contiguous run; a chunked one selects a chunk first.
	   TUObjectArray::GetObjects() returns FUObjectItem* in the first case and FUObjectItem** in the
	   second, so the two expressions are not interchangeable. */
	const bool bIsChunkedObjects = MD7::Globals::GLayouts.ObjectsLayout->GetType() != EObjectsType::Array;

	const std::string DefaultGetObjectItemByIndexBody = bIsChunkedObjects
	                                                        ? R"({
	/* Chunked object array. Change this if the game stores its objects some other way. */
	TUObjectArray* Objects = GetGObjects();

	if (!Objects || Index < 0 || Index >= Objects->Num())
		return nullptr;

	FUObjectItem** Chunks = Objects->GetObjects();

	if (!Chunks)
		return nullptr;

	const int32 ChunkIndex = Index / TUObjectArray::ElementsPerChunk;

	FUObjectItem* Chunk = reinterpret_cast<FUObjectItem*>(
	    DecryptionUtils::DecryptObjectsChunk(reinterpret_cast<uintptr_t>(Chunks[ChunkIndex]), ChunkIndex));

	if (!Chunk)
		return nullptr;

	/* Scaled by Stride, not by sizeof(FUObjectItem): C++ rounds the struct up to its alignment, so
	   the subscript operator would drift whenever the engine's element size is not a multiple of it. */
	const uint8* Item = reinterpret_cast<const uint8*>(Chunk) + ((Index % TUObjectArray::ElementsPerChunk) * FUObjectItem::Stride);

	return reinterpret_cast<const FUObjectItem*>(Item);
}
)"
	                                                        : R"({
	/* Fixed object array. Change this if the game stores its objects some other way. */
	TUObjectArray* Objects = GetGObjects();

	if (!Objects || Index < 0 || Index >= Objects->Num())
		return nullptr;

	FUObjectItem* Items = Objects->GetObjects();

	if (!Items)
		return nullptr;

	/* Scaled by Stride, not by sizeof(FUObjectItem): C++ rounds the struct up to its alignment, so
	   the subscript operator would drift whenever the engine's element size is not a multiple of it. */
	const uint8* Item = reinterpret_cast<const uint8*>(Items) + (Index * FUObjectItem::Stride);

	return reinterpret_cast<const FUObjectItem*>(Item);
}
)";

	const std::string DefaultGetObjectByIndexBody = R"({
	const FUObjectItem* Item = GetObjectItemByIndex(Index);

	return Item ? Item->GetObject() : nullptr;
}
)";

	std::string DefaultGetNameByIndexBody;

	if (MD7::Globals::GLayouts.NamesLayout->GetType() == ENamesType::Array)
	{
		const auto NameLayout = reinterpret_cast<FNameArrayLayout*>(MD7::Globals::GLayouts.NamesLayout.get());

		/* The legacy container holds its chunk table inline, so the table base is the address of the
		   Chunks member rather than its value. Entries are NUL-terminated, and the packed Index field
		   carries the wide flag in its low bit. */
		const std::string WideTest = NameLayout->FNameEntry.WideMask == -1
		                                 ? "false /* this game uses a custom wide-name predicate: supply it here */"
		                                 : fmt::format("(Entry->GetIndex() & 0x{:X}) != 0", NameLayout->FNameEntry.WideMask);

		/* Entries here are NUL-terminated with no stored length, so the only way to bound a read is
		   to stop at the first NUL - DecodeNameString already does that, reading Entry->String one
		   character at a time. A decryptor needs the opposite: the whole buffer up front, since most
		   ciphers can't be undone one byte at a time without knowing where the string ends. Copying
		   that full NAME_SIZE buffer *before* any NUL check turns "reads a few live bytes" into
		   "always reads 1024 bytes from entry storage", which is just as likely to run off the real
		   allocation on a small/legacy chunk as it is to land safely - so this path is only taken when
		   a profile actually asked for it; everything else keeps the original byte-at-a-time read. */
		const bool bNeedsStringDecryption = !CppSettings.DecryptionUtils.DecryptFNameUTF8FuncBody.empty() ||
		                                    !CppSettings.DecryptionUtils.DecryptFNameUTF16FuncBody.empty() ||
		                                    !CppSettings.DecryptionUtils.DecryptFNameUTF32FuncBody.empty();

		const std::string EntryBody = bNeedsStringDecryption
		                                  ? fmt::format(R"(
	// Decrypt on a local copy; never write through Entry->String directly.
	const int32 MaxChars = 0x{0:X} / CharSize;

	uint8 LocalBuffer[0x{0:X}]{{{{}}}};
	std::memcpy(LocalBuffer, Entry->String, sizeof(LocalBuffer));

	if (CharSize == 1)
		DecryptionUtils::DecryptFNameUTF8(reinterpret_cast<char*>(LocalBuffer), MaxChars);
	else
		DecryptionUtils::{1}(reinterpret_cast<{2}*>(LocalBuffer), MaxChars);

	return DecodeNameString(LocalBuffer, MaxChars, CharSize, true);
)",
		                                                NameBufferSize,
		                                                InternalSettings::bUseChar16String ? "DecryptFNameUTF16" : "DecryptFNameUTF32",
		                                                InternalSettings::bUseChar16String ? "char16_t" : "char32_t")
		                                  : fmt::format(R"(
	return DecodeNameString(Entry->String, 0x{:X}, CharSize, true);
)",
		                                                NameBufferSize);

		DefaultGetNameByIndexBody = fmt::format(R"({{
	/* Legacy TNameEntryArray: ordinal chunk indexing, NUL-terminated entries.
	   Change this if the game stores its names some other way. */
	TNameEntryArray* Names = reinterpret_cast<TNameEntryArray*>(GetGNames());

	if (!Names || Index < 0{})
		return "";

	const int32 ChunkIndex = Index / TNameEntryArray::ElementsPerChunk;
	const int32 InChunk    = Index % TNameEntryArray::ElementsPerChunk;

	FNameEntry** Chunk = reinterpret_cast<FNameEntry**>(
	    DecryptionUtils::DecryptFNameChunk(reinterpret_cast<uintptr_t>(Names->GetChunks()[ChunkIndex]), ChunkIndex));

	if (!Chunk)
		return "";

	FNameEntry* Entry = reinterpret_cast<FNameEntry*>(
	    DecryptionUtils::DecryptFNameEntry(reinterpret_cast<uintptr_t>(Chunk[InChunk]), InChunk));

	if (!Entry)
		return "";

	/* Legacy entries are NUL-terminated, so NAME_SIZE is only an upper bound here. */
	const int32 CharSize = ({}) ? EngineInfo::TCharSize : 1;
{}}}
)",
		                                        /* An index past the live count would read a chunk slot that was never set. */
		                                        NameLayout->NumElements != -1 ? " || Index >= Names->GetNumElements()" : "",
		                                        WideTest,
		                                        EntryBody);
	}
	else
	{
		const auto NameLayout = reinterpret_cast<FNamePoolLayout*>(MD7::Globals::GLayouts.NamesLayout.get());

		/* A pool index is a block selector plus a byte offset scaled by Stride, so it is not ordinal:
		   the entry is a packed record whose header carries both the length and the wide flag. */
		const std::string LengthExpr = NameLayout->FNameEntry.LengthShift == -1
		                                   ? "0 /* this game uses a custom length extractor: supply it here */"
		                                   : (NameLayout->FNameEntry.LengthMask == -1
		                                          ? fmt::format("Entry->GetHeader() >> 0x{:X}", NameLayout->FNameEntry.LengthShift)
		                                          : fmt::format("(Entry->GetHeader() >> 0x{:X}) & 0x{:X}", NameLayout->FNameEntry.LengthShift, NameLayout->FNameEntry.LengthMask));

		const std::string WideTest = NameLayout->FNameEntry.WideMask == -1
		                                 ? "false /* this game uses a custom wide-name predicate: supply it here */"
		                                 : fmt::format("(Entry->GetHeader() & 0x{:X}) != 0", NameLayout->FNameEntry.WideMask);

		const std::string OutlineNumberBlock =
		    !InternalSettings::bUseOutlineNumberName
		        ? ""
		        : fmt::format(R"(
	/* A zero length marks an outline-number entry: the base entry's index and a Number, not characters. */
	if (Length == 0)
	{{
		int32 BaseIndex = 0;
		int32 Number    = 0;
		std::memcpy(&BaseIndex, reinterpret_cast<const uint8*>(Entry) + 0x{:X}, sizeof(BaseIndex));
		std::memcpy(&Number, reinterpret_cast<const uint8*>(Entry) + 0x{:X}, sizeof(Number));

		if (BaseIndex == Index)
			return "";

		const std::string Base = GetNameByIndex(BaseIndex);

		if (Base.empty())
			return "";

		/* The engine stores Number as the suffix plus one, with 0 meaning "no suffix". */
		return Number > 0 ? Base + "_" + std::to_string(Number - 1) : Base;
	}}
)",
		                      NameLayout->FNameEntry.GetRedirectBaseIndexOffset(),
		                      NameLayout->FNameEntry.GetRedirectNumberOffset());

		/* Only trusted where the allocator declares it, right before the block table: a field found
		   elsewhere may have matched the block count by chance and would then hide live blocks. */
		const bool bHasCurrentBlock       = NameLayout->MaxChunkIndex != -1 && NameLayout->MaxChunkIndex + static_cast<int32>(2 * sizeof(int32)) == NameLayout->Blocks;
		const std::string BlockBoundCheck = bHasCurrentBlock ? R"(
	/* Blocks past the allocator's current one were never handed out. */
	if (ChunkIdx > Names->GetMaxChunkIndex())
		return "";
)"
		                                                     : "";

		DefaultGetNameByIndexBody = fmt::format(R"({{
	/* FNamePool: the index splits into a block and a byte offset scaled by FNameEntry::Stride.
	   Change this if the game stores its names some other way. */
	FNamePool* Names = reinterpret_cast<FNamePool*>(GetGNames());

	if (!Names || Index < 0)
		return "";

	const int32 ChunkIdx = Index >> FNamePool::BlocksBit;
	const int32 InChunk  = Index & ((1 << FNamePool::BlocksBit) - 1);
{}
	const uint8* Block = reinterpret_cast<const uint8*>(
	    DecryptionUtils::DecryptFNameChunk(reinterpret_cast<uintptr_t>(Names->GetBlocks()[ChunkIdx]), ChunkIdx));

	if (!Block)
		return "";

	const FNameEntry* Entry = reinterpret_cast<const FNameEntry*>(
	    DecryptionUtils::DecryptFNameEntry(reinterpret_cast<uintptr_t>(Block + InChunk * FNameEntry::Stride), InChunk));

	const int32 Length = {};
{}
	if (Length <= 0 || Length > 0x{:X})
		return "";

	// Pool entries are packed and not NUL-terminated; header length is the exact extent.
	const int32 CharSize = ({}) ? EngineInfo::TCharSize : 1;

	// Decrypt on a local copy; never write through Entry->String directly.
	const int32 MaxChars      = 0x{:X} / CharSize;
	const int32 ClampedLength = Length < MaxChars ? Length : MaxChars;

	const uint8* StringAddr = reinterpret_cast<const uint8*>(
	    DecryptionUtils::DecryptFNameStringAddr(reinterpret_cast<uintptr_t>(Entry->String)));

	uint8 LocalBuffer[0x{:X}]{{}};
	std::memcpy(LocalBuffer, StringAddr, ClampedLength * CharSize);

	if (CharSize == 1)
		DecryptionUtils::DecryptFNameUTF8(reinterpret_cast<char*>(LocalBuffer), ClampedLength);
	else
		DecryptionUtils::{}(reinterpret_cast<{}*>(LocalBuffer), ClampedLength);

	return DecodeNameString(LocalBuffer, ClampedLength, CharSize, false);
}}
)",
		                                        BlockBoundCheck,
		                                        LengthExpr,
		                                        OutlineNumberBlock,
		                                        NameBufferSize,
		                                        WideTest,
		                                        NameBufferSize,
		                                        NameBufferSize,
		                                        InternalSettings::bUseChar16String ? "DecryptFNameUTF16" : "DecryptFNameUTF32",
		                                        InternalSettings::bUseChar16String ? "char16_t" : "char32_t");
	}

	BasicCpp << fmt::format(R"(uintptr_t InSDKUtils::GetGNames()
{})",
	                        MD7::Globals::GSettings.CppGenerator.InSDKUtils.GetGNamesFuncBody.empty() ? DefaultGetGNamesBody : MD7::Globals::GSettings.CppGenerator.InSDKUtils.GetGNamesFuncBody);

	BasicCpp << "\n";

	BasicCpp << fmt::format(R"(TUObjectArray* InSDKUtils::GetGObjects()
{})",
	                        MD7::Globals::GSettings.CppGenerator.InSDKUtils.GetGObjectsBody.empty() ? DefaultGetGObjectsBody : MD7::Globals::GSettings.CppGenerator.InSDKUtils.GetGObjectsBody);

	BasicCpp << "\n";

	BasicCpp << fmt::format(R"(std::string InSDKUtils::GetNameByIndex(int32 Index)
{})",
	                        MD7::Globals::GSettings.CppGenerator.InSDKUtils.GetNameByIndexFuncBody.empty() ? DefaultGetNameByIndexBody : MD7::Globals::GSettings.CppGenerator.InSDKUtils.GetNameByIndexFuncBody);

	BasicCpp << "\n";

	BasicCpp << fmt::format(R"(UObject* InSDKUtils::GetObjectByIndex(int32 Index)
{})",
	                        MD7::Globals::GSettings.CppGenerator.InSDKUtils.GetObjectByIndexFuncBody.empty() ? DefaultGetObjectByIndexBody : MD7::Globals::GSettings.CppGenerator.InSDKUtils.GetObjectByIndexFuncBody);

	BasicCpp << "\n";

	BasicCpp << fmt::format(R"(const FUObjectItem* InSDKUtils::GetObjectItemByIndex(int32 Index)
{})",
	                        MD7::Globals::GSettings.CppGenerator.InSDKUtils.GetObjectItemByIndexFuncBody.empty() ? DefaultGetObjectItemByIndexBody : MD7::Globals::GSettings.CppGenerator.InSDKUtils.GetObjectItemByIndexFuncBody);

	BasicHpp << R"(
namespace BasicFilesImplUtils
{
	// Helper functions for GetStaticClass and GetStaticBPGeneratedClass
	UClass* FindClassByName(const std::string& Name, bool bByFullName = false);
	UClass* FindClassByFullName(const std::string& Name);

	std::string GetObjectName(class UClass* Class);
	int32 GetObjectIndex(class UClass* Class);

	/* FName represented as a uint64. */
	uint64 GetObjFNameAsUInt64(class UClass* Class);

	UObject* GetObjectByIndex(int32 Index);

	UFunction* FindFunctionByFName(const FName* Name);

	FName StringToName(const TCHAR* Name);

	UObject* GetDefaultObjectImpl(UClass* ClassInstance);
}
)";

	BasicCpp << R"(
class UClass* BasicFilesImplUtils::FindClassByName(const std::string& Name, bool bByFullName)
{
	return bByFullName ? UObject::FindClass(Name) : UObject::FindClassFast(Name);
}

class UClass* BasicFilesImplUtils::FindClassByFullName(const std::string& Name)
{
	return UObject::FindClass(Name);
}

std::string BasicFilesImplUtils::GetObjectName(class UClass* Class)
{
	return Class->GetName();
}

int32 BasicFilesImplUtils::GetObjectIndex(class UClass* Class)
{
	return Class->GetIndex();
}
)";

	/* The members that identify a name, read one by one: a raw 8-byte read would take in whatever
	   follows a 4-byte FName and miss the Number of a wider one. */
	BasicCpp << fmt::format(R"(
uint64 BasicFilesImplUtils::GetObjFNameAsUInt64(class UClass* Class)
{{
	return {};
}}
)",
	                        InternalSettings::bUseOutlineNumberName
	                            ? "static_cast<uint32>(Class->Name.GetComparisonIndex())"
	                            : "(static_cast<uint64>(static_cast<uint32>(Class->Name.GetNumber())) << 32) | static_cast<uint32>(Class->Name.GetComparisonIndex())");

	BasicCpp << R"(
class UObject* BasicFilesImplUtils::GetObjectByIndex(int32 Index)
{
	return InSDKUtils::GetObjectByIndex(Index);
}

UFunction* BasicFilesImplUtils::FindFunctionByFName(const FName* Name)
{
	for (int i = 0; i < InSDKUtils::GetGObjects()->Num(); ++i)
	{
		UObject* Object = InSDKUtils::GetObjectByIndex(i);

		if (!Object)
			continue;

		if (Object->Name == *Name)
			return static_cast<UFunction*>(Object);
	}

	return nullptr;
}
)";

	std::string StringToNameOwnerName = "UKismetStringLibrary";
	if (const UEClass StringToNameOwner = GetStringToNameOwner())
		StringToNameOwnerName = GetStructPrefixedName(StructWrapper(StringToNameOwner));
	else
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "GenerateBasicFiles: No class owns 'Conv_StringToName', StringToName will not compile.\n");

	BasicCpp << fmt::format(R"(
FName BasicFilesImplUtils::StringToName(const TCHAR* Name)
{{
	return {}::Conv_StringToName(FString(Name));
}}
)",
	                        StringToNameOwnerName);

	BasicCpp << R"(
UObject* BasicFilesImplUtils::GetDefaultObjectImpl(UClass* Class)
{
	if (Class)
		return Class->GetClassDefaultObject();

	return nullptr;
}
)";

	BasicHpp << R"(
const FName& GetStaticName(const TCHAR* Name, FName& StaticName);
)";

	BasicCpp << R"(
const FName& GetStaticName(const TCHAR* Name, FName& StaticName)
{
	if (StaticName.IsNone())
	{
		StaticName = BasicFilesImplUtils::StringToName(Name);
	}

	return StaticName;
}
)";

	/* Implementation of 'UObject::StaticClass()', templated to allow for a per-class local static class-pointer */
	BasicHpp << R"(
template<bool bIsFullName = false>
class UClass* GetStaticClassImpl(const char* Name, class UClass*& StaticClass)
{
	if (StaticClass == nullptr)
	{
		if constexpr (bIsFullName) {
			StaticClass = BasicFilesImplUtils::FindClassByFullName(Name);
		}
		else /* default */ {
			StaticClass = BasicFilesImplUtils::FindClassByName(Name);
		}
	}

	return StaticClass;
}
)";

	/* Implementation of 'UObject::StaticClass()' for 'BlueprintGeneratedClass', templated to allow for a per-class local static class-index */
	BasicHpp << R"(
template<bool bIsFullName = false>
class UClass* GetStaticBPGeneratedClass(const char* Name, int32& ClassIdx, uint64& ClassNameIdx)
{
	/* Could be external function, not really unique to this StaticClass functon */
	static auto SetClassIndex = [](UClass* Class, int32& Index, uint64& ClassName) -> UClass*
		{
			if (Class)
			{
				Index = BasicFilesImplUtils::GetObjectIndex(Class);
				ClassName = BasicFilesImplUtils::GetObjFNameAsUInt64(Class);
			}

			return Class;
		};

	/* Use the full name to find an object */
	if constexpr (bIsFullName)
	{
		if (ClassIdx == 0x0) [[unlikely]]
			return SetClassIndex(BasicFilesImplUtils::FindClassByFullName(Name), ClassIdx, ClassNameIdx);

		UClass* ClassObj = reinterpret_cast<UClass*>(BasicFilesImplUtils::GetObjectByIndex(ClassIdx));

		/* Could use cast flags too to save some string comparisons */
		if (!ClassObj || BasicFilesImplUtils::GetObjFNameAsUInt64(ClassObj) != ClassNameIdx)
			return SetClassIndex(BasicFilesImplUtils::FindClassByFullName(Name), ClassIdx, ClassNameIdx);

		return ClassObj;
	}
	else /* Default, use just the name to find an object*/
	{
		if (ClassIdx == 0x0) [[unlikely]]
			return SetClassIndex(BasicFilesImplUtils::FindClassByName(Name), ClassIdx, ClassNameIdx);

		UClass* ClassObj = reinterpret_cast<UClass*>(BasicFilesImplUtils::GetObjectByIndex(ClassIdx));

		/* Could use cast flags too to save some string comparisons */
		if (!ClassObj || BasicFilesImplUtils::GetObjFNameAsUInt64(ClassObj) != ClassNameIdx)
			return SetClassIndex(BasicFilesImplUtils::FindClassByName(Name), ClassIdx, ClassNameIdx);

		return ClassObj;
	}
}
)";

	/* Implementation of 'UObject::StaticClass()', templated to allow for a per-object local static */
	BasicHpp << R"(
template<class ClassType>
ClassType* GetDefaultObjImpl()
{
	return reinterpret_cast<ClassType*>(BasicFilesImplUtils::GetDefaultObjectImpl(ClassType::StaticClass()));
}
)";

	BasicHpp << R"(
#define STATIC_CLASS_IMPL(NameString) \
{ \
    static UClass* Clss = nullptr; \
    return GetStaticClassImpl(NameString, Clss); \
}

#define STATIC_CLASS_IMPL_FULLNAME(FullNameString) \
{ \
    static UClass* Clss = nullptr; \
    return GetStaticClassImpl<true>(FullNameString, Clss); \
}

#define BP_STATIC_CLASS_IMPL(NameString) \
{ \
    static int32 ClassIdx = 0;   \
    static uint64 ClassName = 0; \
    return GetStaticBPGeneratedClass(NameString, ClassIdx, ClassName); \
}

#define BP_STATIC_CLASS_IMPL_FULLNAME(FullNameString) \
{ \
    static int32 ClassIdx = 0;   \
    static uint64 ClassName = 0; \
    return GetStaticBPGeneratedClass<true>(FullNameString, ClassIdx, ClassName); \
}

#define STATIC_NAME_IMPL(NameString) \
{ \
    static FName Name = FName(); \
    return GetStaticName(NameString, Name); \
}
)";

	/* Members shared by both FUObjectItem layouts: the serial number weak pointers are checked against.
	   GetObject() is the Object field's accessor. */
	auto AddObjectItemExtras = [](PredefinedStruct& FUObjectItem)
	{
		const int32 SerialNumber = MD7::Globals::GInSDKOffsets.FUObjectItem.SerialNumber;

		if (SerialNumber != -1 && SerialNumber + static_cast<int32>(sizeof(int32)) <= FUObjectItem.Size)
		{
			FUObjectItem.Properties.push_back(PredefinedMember{
			    .Comment           = "NOT AUTO-GENERATED PROPERTY",
			    .Type              = "int32",
			    .Name              = "SerialNumber",
			    .Offset            = SerialNumber,
			    .Size              = sizeof(int32),
			    .ArrayDim          = 0x1,
			    .Alignment         = alignof(int32),
			    .bIsStatic         = false,
			    .bIsZeroSizeMember = false,
			    .bIsBitField       = false,
			    .BitIndex          = 0xFF});
		}
	};

	if (MD7::Globals::GLayouts.ObjectsLayout->GetType() == EObjectsType::Array)
	{
		const auto ObjLayout        = reinterpret_cast<FFixedUObjectArrayLayout*>(MD7::Globals::GLayouts.ObjectsLayout.get());
		const int32 ObjectArraySize = (std::max)({FieldEnd(ObjLayout->Objects, (int32)sizeof(void*)), FieldEnd(ObjLayout->MaxObjects, (int32)sizeof(int32)), FieldEnd(ObjLayout->NumObjects, (int32)sizeof(int32))});

		// Start class 'FUObjectItem'
		PredefinedStruct FUObjectItem = PredefinedStruct{
		    .UniqueName = "FUObjectItem", .Size = ObjLayout->FUObjectItem.Size, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = false, .bIsUnion = false, .Super = nullptr};

		FUObjectItem.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "constexpr int32",
		    .Name              = "Stride",
		    .Offset            = 0x0,
		    .Size              = sizeof(int32),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(int32),
		    .bIsStatic         = true,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF,
		    .DefaultValue      = fmt::format("0x{:X}", ObjLayout->FUObjectItem.Size)});

		FUObjectItem.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "class UObject*",
		    .Name              = "Object",
		    .Offset            = ObjLayout->FUObjectItem.Object,
		    .Size              = sizeof(void*),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(void*),
		    .bIsStatic         = false,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF});

		AddObjectItemExtras(FUObjectItem);
		SortMembers(FUObjectItem.Properties);
		GenerateStruct(&FUObjectItem, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);

		// Start class 'TUObjectArray'
		PredefinedStruct TUObjectArray = PredefinedStruct{
		    .UniqueName = "TUObjectArray", .Size = ObjectArraySize, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .bIsUnion = false, .Super = nullptr};

		TUObjectArray.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "struct FUObjectItem*",
		    .Name              = "Objects",
		    .Offset            = ObjLayout->Objects,
		    .Size              = sizeof(void*),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(void*),
		    .bIsStatic         = false,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF});

		/* MaxObjects is optional. A member emitted at -1 sorts ahead of every real field and leaves
		   PrevPropertyEnd at 3, which suppresses the padding before the first real member and shifts
		   the entire struct -- and its own offset assertion could never hold anyway. */
		if (ObjLayout->MaxObjects != -1)
		{
			TUObjectArray.Properties.push_back(PredefinedMember{
			    .Comment           = "NOT AUTO-GENERATED PROPERTY",
			    .Type              = "int32",
			    .Name              = "MaxElements",
			    .Offset            = ObjLayout->MaxObjects,
			    .Size              = sizeof(int32),
			    .ArrayDim          = 0x1,
			    .Alignment         = alignof(int32),
			    .bIsStatic         = false,
			    .bIsZeroSizeMember = false,
			    .bIsBitField       = false,
			    .BitIndex          = 0xFF});
		}

		TUObjectArray.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "int32",
		    .Name              = "NumElements",
		    .Offset            = ObjLayout->NumObjects,
		    .Size              = sizeof(int32),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(int32),
		    .bIsStatic         = false,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF});

		if (ObjLayout->MaxObjects != -1)
		{
			TUObjectArray.Functions.push_back(PredefinedFunction{
			    .CustomComment  = "",
			    .ReturnType     = "inline int32",
			    .NameWithParams = "Max()",
			    .Body =
			        R"({
	return GetMaxElements();
}
)",
			    .bIsStatic     = false,
			    .bIsConst      = true,
			    .bIsBodyInline = true,
			    .bIsCtor       = false});
		}

		TUObjectArray.Functions.push_back(PredefinedFunction{
		    .CustomComment  = "",
		    .ReturnType     = "inline int32",
		    .NameWithParams = "Num()",
		    .Body =
		        R"({
	return GetNumElements();
}
)",
		    .bIsStatic     = false,
		    .bIsConst      = true,
		    .bIsBodyInline = true,
		    .bIsCtor       = false});

		SortMembers(TUObjectArray.Properties);
		GenerateStruct(&TUObjectArray, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);
	}
	else
	{
		auto ObjLayout              = reinterpret_cast<FChunkedUObjectArrayLayout*>(MD7::Globals::GLayouts.ObjectsLayout.get());
		const int32 ObjectArraySize = std::max({FieldEnd(ObjLayout->Objects, (int32)sizeof(void*)), FieldEnd(ObjLayout->MaxElements, (int32)sizeof(int32)), FieldEnd(ObjLayout->NumElements, (int32)sizeof(int32)), FieldEnd(ObjLayout->MaxChunks, (int32)sizeof(int32)), FieldEnd(ObjLayout->NumChunks, (int32)sizeof(int32))});

		// Start class 'FUObjectItem'
		PredefinedStruct FUObjectItem = PredefinedStruct{
		    .UniqueName = "FUObjectItem", .Size = ObjLayout->FUObjectItem.Size, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = false, .bIsUnion = false, .Super = nullptr};

		/* The engine's element stride, which is not sizeof(FUObjectItem): C++ rounds the struct up to
		   its alignment, so a detected size of 0x14 becomes a sizeof of 0x18 and indexing with the
		   subscript operator would drift 4 bytes per element. Stride is what the array actually
		   advances by, so object lookups scale by this rather than by sizeof. */
		FUObjectItem.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "constexpr int32",
		    .Name              = "Stride",
		    .Offset            = 0x0,
		    .Size              = sizeof(int32),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(int32),
		    .bIsStatic         = true,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF,
		    .DefaultValue      = fmt::format("0x{:X}", ObjLayout->FUObjectItem.Size)});

		FUObjectItem.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "class UObject*",
		    .Name              = "Object",
		    .Offset            = ObjLayout->FUObjectItem.Object,
		    .Size              = sizeof(void*),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(void*),
		    .bIsStatic         = false,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF});

		AddObjectItemExtras(FUObjectItem);
		SortMembers(FUObjectItem.Properties);
		GenerateStruct(&FUObjectItem, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);

		// Start class 'TUObjectArray'
		PredefinedStruct TUObjectArray = PredefinedStruct{
		    .UniqueName = "TUObjectArray", .Size = ObjectArraySize, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .bIsUnion = false, .Super = nullptr};

		/* Static members of TUObjectArray */
		TUObjectArray.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "constexpr int32",
		    .Name              = "ElementsPerChunk",
		    .Offset            = 0x0,
		    .Size              = sizeof(int32),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(int32),
		    .bIsStatic         = true,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF,
		    .DefaultValue      = fmt::format("0x{:X}", ObjLayout->ElementsPerChunk)});

		/* Non-static members of TUObjectArray */
		TUObjectArray.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "struct FUObjectItem**",
		    .Name              = "Objects",
		    .Offset            = ObjLayout->Objects,
		    .Size              = sizeof(void*),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(void*),
		    .bIsStatic         = false,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF});

		/* Only NumElements is required by FChunkedUObjectArrayLayout::IsValid; the rest stay -1 when
		   they could not be located. A member emitted at -1 sorts ahead of every real field and leaves
		   PrevPropertyEnd at 3, which suppresses the padding before the first real member and shifts
		   the whole struct -- and its own offset assertion could never hold anyway. */
		const std::pair<const char*, int32> Counters[] = {
		    {"MaxElements", ObjLayout->MaxElements},
		    {"NumElements", ObjLayout->NumElements},
		    {"MaxChunks", ObjLayout->MaxChunks},
		    {"NumChunks", ObjLayout->NumChunks},
		};

		for (const auto& [CounterName, CounterOffset] : Counters)
		{
			if (CounterOffset == -1)
				continue;

			TUObjectArray.Properties.push_back(PredefinedMember{
			    .Comment           = "NOT AUTO-GENERATED PROPERTY",
			    .Type              = "int32",
			    .Name              = CounterName,
			    .Offset            = CounterOffset,
			    .Size              = sizeof(int32),
			    .ArrayDim          = 0x1,
			    .Alignment         = alignof(int32),
			    .bIsStatic         = false,
			    .bIsZeroSizeMember = false,
			    .bIsBitField       = false,
			    .BitIndex          = 0xFF});
		}

		TUObjectArray.Functions.push_back(PredefinedFunction{
		    .CustomComment  = "",
		    .ReturnType     = "inline int32",
		    .NameWithParams = "Num()",
		    .Body =
		        R"({
	return GetNumElements();
}
)",
		    .bIsStatic     = false,
		    .bIsConst      = true,
		    .bIsBodyInline = true,
		    .bIsCtor       = false});

		if (ObjLayout->MaxElements != -1)
		{
			TUObjectArray.Functions.push_back(PredefinedFunction{
			    .CustomComment  = "",
			    .ReturnType     = "inline int32",
			    .NameWithParams = "Max()",
			    .Body =
			        R"({
	return GetMaxElements();
}
)",
			    .bIsStatic     = false,
			    .bIsConst      = true,
			    .bIsBodyInline = true,
			    .bIsCtor       = false});
		}

		SortMembers(TUObjectArray.Properties);
		GenerateStruct(&TUObjectArray, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);
	}
	// End class 'TUObjectArray'


	// Start struct 'FNameEntry' and the names container
	if (MD7::Globals::GLayouts.NamesLayout->GetType() == ENamesType::Array)
	{
		const auto NameLayout = reinterpret_cast<FNameArrayLayout*>(MD7::Globals::GLayouts.NamesLayout.get());

		constexpr int32 EntryAlignment = alignof(int32);

		const int32 EntrySize = (std::max)({FieldEnd(NameLayout->FNameEntry.Index, (int32)sizeof(int32)), FieldEnd(NameLayout->FNameEntry.String, NameBufferSize)});

		PredefinedStruct NameEntryStruct = PredefinedStruct{
		    .UniqueName = "FNameEntry", .Size = EntrySize, .Alignment = EntryAlignment, .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = false, .bIsUnion = false, .Super = nullptr};

		NameEntryStruct.Properties =
		    {
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "int32",
		            .Name              = "Index",
		            .Offset            = NameLayout->FNameEntry.Index,
		            .Size              = sizeof(int32),
		            .ArrayDim          = 0x1,
		            .Alignment         = alignof(int32),
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "char",
		            .Name              = "String",
		            .Offset            = NameLayout->FNameEntry.String,
		            .Size              = sizeof(char),
		            .ArrayDim          = NameBufferSize,
		            .Alignment         = alignof(char),
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		    };

		SortMembers(NameEntryStruct.Properties);
		GenerateStruct(&NameEntryStruct, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);

		// Start class 'TNameEntryArray'
		const int32 NameArraySize = (std::max)({FieldEnd(NameLayout->Chunks, (int32)sizeof(void*)), FieldEnd(NameLayout->NumElements, (int32)sizeof(int32))});

		PredefinedStruct TNameEntryArray = PredefinedStruct{
		    .UniqueName = "TNameEntryArray", .Size = NameArraySize, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .bIsUnion = false, .Super = nullptr};

		/* Static members of TNameEntryArray */
		TNameEntryArray.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "constexpr int32",
		    .Name              = "ElementsPerChunk",
		    .Offset            = 0x0,
		    .Size              = sizeof(int32),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(int32),
		    .bIsStatic         = true,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF,
		    .DefaultValue      = fmt::format("0x{:X}", NameLayout->ElementsPerChunk)});

		/* Non-static members of TNameEntryArray. The engine holds the chunk table inline as
		   'FNameEntry** Chunks[ChunkTableSize]', but that length is never detected, so it is typed as
		   a raw address instead of a pointer: indexing a single 'FNameEntry**' would dereference
		   chunk 0 and walk its entries rather than select a chunk. The padding synthesized up to
		   NumElements reveals the real table length. */
		TNameEntryArray.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "uintptr_t",
		    .Name              = "Chunks",
		    .Offset            = NameLayout->Chunks,
		    .Size              = sizeof(void*),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(void*),
		    .bIsStatic         = false,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF});

		if (NameLayout->NumElements != -1)
		{
			TNameEntryArray.Properties.push_back(PredefinedMember{
			    .Comment           = "NOT AUTO-GENERATED PROPERTY",
			    .Type              = "int32",
			    .Name              = "NumElements",
			    .Offset            = NameLayout->NumElements,
			    .Size              = sizeof(int32),
			    .ArrayDim          = 0x1,
			    .Alignment         = alignof(int32),
			    .bIsStatic         = false,
			    .bIsZeroSizeMember = false,
			    .bIsBitField       = false,
			    .BitIndex          = 0xFF});

			TNameEntryArray.Functions.push_back(PredefinedFunction{
			    .CustomComment  = "",
			    .ReturnType     = "inline int32",
			    .NameWithParams = "Num()",
			    .Body =
			        R"({
	return GetNumElements();
}
)",
			    .bIsStatic     = false,
			    .bIsConst      = true,
			    .bIsBodyInline = true,
			    .bIsCtor       = false});
		}

		/* The table is inline, so it starts at the Chunks member, not at its value. */
		TNameEntryArray.Functions.push_back(PredefinedFunction{
		    .CustomComment  = "",
		    .ReturnType     = "inline FNameEntry** const*",
		    .NameWithParams = "GetChunks()",
		    .Body =
		        R"({
	return reinterpret_cast<FNameEntry** const*>(&Chunks);
}
)",
		    .bIsStatic     = false,
		    .bIsConst      = true,
		    .bIsBodyInline = true,
		    .bIsCtor       = false});

		SortMembers(TNameEntryArray.Properties);
		GenerateStruct(&TNameEntryArray, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);
	}
	else
	{
		const auto NameLayout = reinterpret_cast<FNamePoolLayout*>(MD7::Globals::GLayouts.NamesLayout.get());

		constexpr int32 EntryAlignment = alignof(uint16);

		const int32 EntrySize = (std::max)({FieldEnd(NameLayout->FNameEntry.Header, (int32)sizeof(uint16)), FieldEnd(NameLayout->FNameEntry.String, NameBufferSize)});

		PredefinedStruct NameEntryStruct = PredefinedStruct{
		    .UniqueName = "FNameEntry", .Size = EntrySize, .Alignment = EntryAlignment, .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = false, .bIsUnion = false, .Super = nullptr};

		/* Static members of FNameEntry */
		NameEntryStruct.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "constexpr int32",
		    .Name              = "Stride",
		    .Offset            = 0x0,
		    .Size              = sizeof(int32),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(int32),
		    .bIsStatic         = true,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF,
		    .DefaultValue      = fmt::format("0x{:X}", NameLayout->FNameEntry.Stride)});

		/* Non-static members of FNameEntry */
		NameEntryStruct.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "uint16",
		    .Name              = "Header",
		    .Offset            = NameLayout->FNameEntry.Header,
		    .Size              = sizeof(uint16),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(uint16),
		    .bIsStatic         = false,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF});

		NameEntryStruct.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "char",
		    .Name              = "String",
		    .Offset            = NameLayout->FNameEntry.String,
		    .Size              = sizeof(char),
		    .ArrayDim          = NameBufferSize,
		    .Alignment         = alignof(char),
		    .bIsStatic         = false,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF});

		SortMembers(NameEntryStruct.Properties);
		GenerateStruct(&NameEntryStruct, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);

		/* Start class 'FNamePool'. Only the FNameEntryAllocator portion is detected, so this stops at
		   the block table -- the engine's FNamePool continues with its name hash tables. */
		const int32 NamePoolSize = (std::max)({FieldEnd(NameLayout->MaxChunkIndex, (int32)sizeof(int32)), FieldEnd(NameLayout->ByteCursor, (int32)sizeof(int32)), FieldEnd(NameLayout->Blocks, (int32)sizeof(void*))});

		PredefinedStruct FNamePool = PredefinedStruct{
		    .UniqueName = "FNamePool", .Size = NamePoolSize, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .bIsUnion = false, .Super = nullptr};

		/* Static members of FNamePool */
		FNamePool.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "constexpr int32",
		    .Name              = "BlocksBit",
		    .Offset            = 0x0,
		    .Size              = sizeof(int32),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(int32),
		    .bIsStatic         = true,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF,
		    .DefaultValue      = fmt::format("0x{:X}", NameLayout->BlocksBit)});

		/* Non-static members of FNamePool */
		const std::pair<const char*, int32> Cursors[] = {
		    {"MaxChunkIndex", NameLayout->MaxChunkIndex},
		    {"ByteCursor", NameLayout->ByteCursor},
		};

		for (const auto& [CursorName, CursorOffset] : Cursors)
		{
			if (CursorOffset == -1)
				continue;

			FNamePool.Properties.push_back(PredefinedMember{
			    .Comment           = "NOT AUTO-GENERATED PROPERTY",
			    .Type              = "int32",
			    .Name              = CursorName,
			    .Offset            = CursorOffset,
			    .Size              = sizeof(int32),
			    .ArrayDim          = 0x1,
			    .Alignment         = alignof(int32),
			    .bIsStatic         = false,
			    .bIsZeroSizeMember = false,
			    .bIsBitField       = false,
			    .BitIndex          = 0xFF});
		}

		/* Typed as a raw address for the same reason as TNameEntryArray::Chunks -- the engine's
		   'uint8* Blocks[FNameMaxBlocks]' is inline and its length is never detected. */
		FNamePool.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "uintptr_t",
		    .Name              = "Blocks",
		    .Offset            = NameLayout->Blocks,
		    .Size              = sizeof(void*),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(void*),
		    .bIsStatic         = false,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF});

		/* MaxChunkIndex is the highest block index in use, not a count, hence the + 1. */
		if (NameLayout->MaxChunkIndex != -1)
		{
			FNamePool.Functions.push_back(PredefinedFunction{
			    .CustomComment  = "",
			    .ReturnType     = "inline int32",
			    .NameWithParams = "NumBlocks()",
			    .Body =
			        R"({
	return GetMaxChunkIndex() + 1;
}
)",
			    .bIsStatic     = false,
			    .bIsConst      = true,
			    .bIsBodyInline = true,
			    .bIsCtor       = false});
		}

		/* The table is inline, so it starts at the Blocks member, not at its value. */
		FNamePool.Functions.push_back(PredefinedFunction{
		    .CustomComment  = "",
		    .ReturnType     = "inline const uint8* const*",
		    .NameWithParams = "GetBlocks()",
		    .Body =
		        R"({
	return reinterpret_cast<const uint8* const*>(&Blocks);
}
)",
		    .bIsStatic     = false,
		    .bIsConst      = true,
		    .bIsBodyInline = true,
		    .bIsCtor       = false});

		SortMembers(FNamePool.Properties);
		GenerateStruct(&FNamePool, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);
	}
	// End names container

	/* struct FStringData */

	/* The target's TCHAR width is measured into bUseChar16String, so name the exact-width character
	   type it found. wchar_t cannot express either case: it is 2 bytes on MSVC and 4 on the toolchains
	   this dumper is built with, so it would make the declared size right on one host and wrong on the
	   other. */
	const char* WideCharType = InternalSettings::bUseChar16String ? "char16_t" : "char32_t";
	const int32 WideCharSize = InternalSettings::bUseChar16String ? (int32)sizeof(char16_t) : (int32)sizeof(char32_t);

	PredefinedStruct FStringData = PredefinedStruct{
	    .UniqueName = "FStringData", .Size = NameBufferSize * WideCharSize, .Alignment = WideCharSize, .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = false, .bIsUnion = true, .Super = nullptr};

	FStringData.Properties =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "char",
	            .Name              = "AnsiName",
	            .Offset            = 0x00,
	            .Size              = sizeof(char),
	            .ArrayDim          = NameBufferSize,
	            .Alignment         = alignof(char),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = WideCharType,
	            .Name              = "WideName",
	            .Offset            = 0x0,
	            .Size              = WideCharSize,
	            .ArrayDim          = NameBufferSize,
	            .Alignment         = WideCharSize,
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };


	/* class FName */
	PredefinedStruct FName = PredefinedStruct{
	    .UniqueName = "FName", .Size = MD7::Globals::GOffsets.FName.SizeOf, .Alignment = MD7::Globals::GOffsets.FName.Alignment, .bUseExplictAlignment = MD7::Globals::GOffsets.FName.Alignment > static_cast<int32>(alignof(int32)), .bIsFinal = true, .bIsClass = true, .bIsUnion = false, .Super = nullptr};

	FName.Properties =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "int32",
	            .Name              = "ComparisonIndex",
	            .Offset            = 0x0,
	            .Size              = sizeof(int32),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(int32),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF,
	            .DefaultValue      = "0x0"},
	    };

	if (!InternalSettings::bUseOutlineNumberName)
	{
		FName.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = (InternalSettings::bUseNamePool ? "uint32" : "int32"),
		    .Name              = "Number",
		    .Offset            = MD7::Globals::GOffsets.FName.Number,
		    .Size              = sizeof(int32),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(int32),
		    .bIsStatic         = false,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF,
		    .DefaultValue      = "0x0"});
	}

	if (InternalSettings::bUseCasePreservingName)
	{
		const int32 DisplayIndexOffset = MD7::Globals::GOffsets.FName.Number == 4 ? 0x8 : 0x4;

		FName.Properties.push_back(PredefinedMember{
		    .Comment           = "NOT AUTO-GENERATED PROPERTY",
		    .Type              = "int32",
		    .Name              = "DisplayIndex",
		    .Offset            = DisplayIndexOffset,
		    .Size              = sizeof(int32),
		    .ArrayDim          = 0x1,
		    .Alignment         = alignof(int32),
		    .bIsStatic         = false,
		    .bIsZeroSizeMember = false,
		    .bIsBitField       = false,
		    .BitIndex          = 0xFF,
		    .DefaultValue      = "0x0"});
	}

	SortMembers(FName.Properties);

	FName.Functions =
	    {
	        /* constructors */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "constexpr",
	            .NameWithParams = fmt::format("explicit FName(int32 ComparisonIndex{}{})",
	                                          !InternalSettings::bUseOutlineNumberName ? ", uint32 Number = 0" : "",
	                                          InternalSettings::bUseCasePreservingName ? ", int32 DisplayIndex = 0" : ""),
	            .Body =
	                fmt::format(R"(	: ComparisonIndex(ComparisonIndex){}{}
{{
}})",
	                            !InternalSettings::bUseOutlineNumberName ? ", Number(Number)" : "",
	                            InternalSettings::bUseCasePreservingName ? ", DisplayIndex(DisplayIndex)" : ""),
	            .bIsStatic     = false,
	            .bIsConst      = false,
	            .bIsBodyInline = true,
	            .bIsCtor       = true},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "constexpr",
	            .NameWithParams = "FName() = default;",
	            .Body           = "",
	            .bIsStatic      = false,
	            .bIsConst       = false,
	            .bIsBodyInline  = true,
	            .bIsCtor        = true},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "constexpr",
	            .NameWithParams = "FName(const FName&) = default;",
	            .Body           = "",
	            .bIsStatic      = false,
	            .bIsConst       = false,
	            .bIsBodyInline  = true,
	            .bIsCtor        = true},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "constexpr",
	            .NameWithParams = "FName(FName&&) = default;",
	            .Body           = "",
	            .bIsStatic      = false,
	            .bIsConst       = false,
	            .bIsBodyInline  = true,
	            .bIsCtor        = true},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "constexpr FName&",
	            .NameWithParams = "operator=(const FName&) = default;",
	            .Body           = "",
	            .bIsStatic      = false,
	            .bIsConst       = false,
	            .bIsBodyInline  = true,
	            .bIsCtor        = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "constexpr  FName&",
	            .NameWithParams = "operator=(FName&&) = default;",
	            .Body           = "",
	            .bIsStatic      = false,
	            .bIsConst       = false,
	            .bIsBodyInline  = true,
	            .bIsCtor        = false},
	        /* const functions */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "IsNone()",
	            .Body =
	                fmt::format(R"({{
	return !{}{};
}}
)",
	                            InternalSettings::bUseCasePreservingName ? "DisplayIndex" : "GetComparisonIndex()",
	                            !InternalSettings::bUseOutlineNumberName ? " && !GetNumber()" : ""),
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "int32",
	            .NameWithParams = "GetDisplayIndex()",
	            .Body =
	                fmt::format(R"({{
	return {};
}}
)",
	                            InternalSettings::bUseCasePreservingName ? "DisplayIndex" : "GetComparisonIndex()"),
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "std::string",
	            .NameWithParams = "ToString()",
	            .Body           = R"({
	std::string OutputString = InSDKUtils::GetNameByIndex(GetDisplayIndex());

	size_t pos = OutputString.rfind('/');

	if (pos == std::string::npos)
		return OutputString;

	return OutputString.substr(pos + 1);
}
)",
	            .bIsStatic      = false,
	            .bIsConst       = true,
	            .bIsBodyInline  = true,
	            .bIsCtor        = false},
	        /* operators */
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "operator==(const FName& Other)",
	            .Body =
	                fmt::format(R"({{
	return GetComparisonIndex() == Other.GetComparisonIndex(){};
}})",
	                            !InternalSettings::bUseOutlineNumberName ? " && GetNumber() == Other.GetNumber()" : ""),
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "operator!=(const FName& Other)",
	            .Body =
	                fmt::format(R"({{
	return GetComparisonIndex() != Other.GetComparisonIndex(){};
}})",
	                            !InternalSettings::bUseOutlineNumberName ? " || GetNumber() != Other.GetNumber()" : ""),
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	    };

	GenerateStruct(&FName, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);


	BasicHpp <<
	    R"(
template<typename ClassType>
class TSubclassOf
{
	class UClass* ClassPtr;

public:
	TSubclassOf() = default;

	inline TSubclassOf(UClass* Class)
		: ClassPtr(Class)
	{
	}

	inline UClass* Get()
	{
		return ClassPtr;
	}

	inline operator UClass*() const
	{
		return ClassPtr;
	}

	template<typename Target, typename = typename std::enable_if<std::is_base_of_v<Target, ClassType>, bool>::type>
	inline operator TSubclassOf<Target>() const
	{
		return ClassPtr;
	}

	inline UClass* operator->()
	{
		return ClassPtr;
	}

	inline TSubclassOf& operator=(UClass* Class)
	{
		ClassPtr = Class;

		return *this;
	}

	inline bool operator==(const TSubclassOf& Other) const
	{
		return ClassPtr == Other.ClassPtr;
	}

	inline bool operator!=(const TSubclassOf& Other) const
	{
		return ClassPtr != Other.ClassPtr;
	}

	inline bool operator==(UClass* Other) const
	{
		return ClassPtr == Other;
	}

	inline bool operator!=(UClass* Other) const
	{
		return ClassPtr != Other;
	}
};
)";

	// struct FStructBaseChain
	{
		PredefinedStruct FStructBaseChain = PredefinedStruct{
		    .UniqueName = "FStructBaseChain", .Size = sizeof(void*) + sizeof(int32), .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = false, .bIsClass = false, .bIsUnion = false, .Super = nullptr};

		FStructBaseChain.Properties =
		    {
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "FStructBaseChain**",
		            .Name              = "StructBaseChainArray",
		            .Offset            = 0x0,
		            .Size              = sizeof(void*),
		            .ArrayDim          = 0x1,
		            .Alignment         = alignof(void*),
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "int32",
		            .Name              = "NumStructBasesInChainMinusOne",
		            .Offset            = sizeof(void*),
		            .Size              = sizeof(int32),
		            .ArrayDim          = 0x1,
		            .Alignment         = alignof(void*),
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		    };

		GenerateStruct(&FStructBaseChain, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);
	}


	const int32 TextDataSize = (MD7::Globals::GInSDKOffsets.FText.InTextDataString + sizeof(FString));

	/* class FTextData */
	PredefinedStruct FTextData = PredefinedStruct{
	    .UniqueName = "FTextData", .Size = TextDataSize, .Alignment = alignof(FString), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .bIsUnion = false, .Super = nullptr};

	FTextData.Properties =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "class FString",
	            .Name              = "TextSource",
	            .Offset            = MD7::Globals::GInSDKOffsets.FText.InTextDataString,
	            .Size              = sizeof(FString),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(FString),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	BasicHpp << R"(
namespace FTextImpl
{)";
	GenerateStruct(&FTextData, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);
	BasicHpp << "}\n";

	/* class FText */
	PredefinedStruct FText = PredefinedStruct{
	    .UniqueName = "FText", .Size = MD7::Globals::GInSDKOffsets.FText.SizeOf, .Alignment = sizeof(void*), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .bIsUnion = false, .Super = nullptr};

	FText.Properties =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "class FTextImpl::FTextData*",
	            .Name              = "TextData",
	            .Offset            = MD7::Globals::GInSDKOffsets.FText.TextData,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = 0x1,
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	FText.Functions =
	    {
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "const class FString&",
	            .NameWithParams = "GetStringRef()",
	            .Body =
	                R"({
	return TextData->TextSource;
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "std::string",
	            .NameWithParams = "ToString()",
	            .Body =
	                R"({
	return TextData->TextSource.ToString();
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	    };

	GenerateStruct(&FText, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);


	/* Wider than the stock int32 pair wherever a game obfuscates object references. FScriptDelegate
	   and TPersistentObjectPtr are built on it, so sizing it wrongly shifts every member past one. */
	const int32 FWeakObjectPtrSize = MD7::Globals::GInSDKOffsets.WeakObjectProperty.SizeOf > 0 ? MD7::Globals::GInSDKOffsets.WeakObjectProperty.SizeOf : 0x08;

	/* class FWeakObjectPtr */
	PredefinedStruct FWeakObjectPtr = PredefinedStruct{
	    .UniqueName = "FWeakObjectPtr", .Size = FWeakObjectPtrSize, .Alignment = alignof(int32), .bUseExplictAlignment = false, .bIsFinal = false, .bIsClass = true, .bIsUnion = false, .Super = nullptr};

	FWeakObjectPtr.Properties =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "int32",
	            .Name              = "ObjectIndex",
	            .Offset            = 0x0,
	            .Size              = sizeof(int32),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(int32),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "int32",
	            .Name              = "ObjectSerialNumber",
	            .Offset            = 0x4,
	            .Size              = sizeof(int32),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(int32),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	/* A slot is reused once its object is destroyed; only the serial number tells whether it still holds
	   the object the pointer was made for. Items are consulted only when objects are read through them. */
	const bool bCheckSerialNumber = MD7::Globals::GInSDKOffsets.FUObjectItem.SerialNumber != -1 && MD7::Globals::GSettings.CppGenerator.InSDKUtils.GetObjectByIndexFuncBody.empty();

	FWeakObjectPtr.Functions =
	    {
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "IsValid()",
	            .Body           = bCheckSerialNumber ? R"({
	const int32 Index        = GetObjectIndex();
	const int32 SerialNumber = GetObjectSerialNumber();

	if (SerialNumber == 0 || Index < 0)
		return false;

	const FUObjectItem* Item = InSDKUtils::GetObjectItemByIndex(Index);

	return Item && Item->SerialNumber == SerialNumber && Item->GetObject() != nullptr;
})"
	                                                 : R"({
	const int32 Index = GetObjectIndex();

	return Index > 0 || (GetObjectSerialNumber() > 0 && Index >= 0);
})",
	            .bIsStatic      = false,
	            .bIsConst       = true,
	            .bIsBodyInline  = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "class UObject*",
	            .NameWithParams = "Get()",
	            .Body           = bCheckSerialNumber ? R"({
	const int32 Index        = GetObjectIndex();
	const int32 SerialNumber = GetObjectSerialNumber();

	if (SerialNumber == 0 || Index < 0)
		return nullptr;

	const FUObjectItem* Item = InSDKUtils::GetObjectItemByIndex(Index);

	if (!Item || Item->SerialNumber != SerialNumber)
		return nullptr;

	return Item->GetObject();
})"
	                                                 : R"({
	if (!IsValid())
		return nullptr;
	return InSDKUtils::GetObjectByIndex(GetObjectIndex());
})",
	            .bIsStatic      = false,
	            .bIsConst       = true,
	            .bIsBodyInline  = false,
	            .bIsCtor        = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "class UObject*",
	            .NameWithParams = "operator->()",
	            .Body =
	                R"({
	return Get();
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "operator==(const FWeakObjectPtr& Other)",
	            .Body =
	                R"({
	return GetObjectIndex() == Other.GetObjectIndex() && GetObjectSerialNumber() == Other.GetObjectSerialNumber();
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "operator!=(const FWeakObjectPtr& Other)",
	            .Body =
	                R"({
	return !(*this == Other);
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "operator==(const class UObject* Other)",
	            .Body =
	                R"({
	if (!Other)
		return Get() == nullptr;

	return GetObjectIndex() == Other->GetIndex();
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "bool",
	            .NameWithParams = "operator!=(const class UObject* Other)",
	            .Body =
	                R"({
	return !(*this == Other);
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = false,
	            .bIsCtor       = false},
	    };

	GenerateStruct(&FWeakObjectPtr, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);


	BasicHpp <<
	    R"(
template<typename UEType>
class TWeakObjectPtr : public FWeakObjectPtr
{
public:
	UEType* Get() const
	{
		return static_cast<UEType*>(FWeakObjectPtr::Get());
	}

	UEType* operator->() const
	{
		return static_cast<UEType*>(FWeakObjectPtr::Get());
	}
};
)";


	/*
	 * TPersistentObjectPtr places its ObjectID by natural alignment rather than at a fixed offset, since
	 * FUniqueObjectGuid and FSoftObjectPath align differently. The 32-bit packing would cap that.
	 */
	if constexpr (Utils::Memory::Is32Bit())
		BasicHpp << "\n#pragma pack(pop)\n";

	/* class FUniqueObjectGuid */
	PredefinedStruct FUniqueObjectGuid = PredefinedStruct{
	    .UniqueName = "FUniqueObjectGuid", .Size = 0x10, .Alignment = alignof(uint32), .bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = true, .bIsUnion = false, .Super = nullptr};

	FUniqueObjectGuid.Properties =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "uint32",
	            .Name              = "A",
	            .Offset            = 0x0,
	            .Size              = sizeof(uint32),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(uint32),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "uint32",
	            .Name              = "B",
	            .Offset            = 0x4,
	            .Size              = sizeof(uint32),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(uint32),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "uint32",
	            .Name              = "C",
	            .Offset            = 0x8,
	            .Size              = sizeof(uint32),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(uint32),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "uint32",
	            .Name              = "D",
	            .Offset            = 0xC,
	            .Size              = sizeof(uint32),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(uint32),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	GenerateStruct(&FUniqueObjectGuid, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);


	/* class TPersistentObjectPtr */
	PredefinedStruct TPersistentObjectPtr = PredefinedStruct{
	    .CustomTemplateText   = "template<typename TObjectID>",
	    .UniqueName           = "TPersistentObjectPtr",
	    .Size                 = 0x0,
	    .Alignment            = sizeof(void*),
	    .bUseExplictAlignment = false,
	    .bIsFinal             = false,
	    .bIsClass             = true,
	    .bIsUnion             = false,
	    .Super                = nullptr};

	/* Both fields sit behind FWeakObjectPtr, which is wider than a pointer wherever object references are obfuscated. */
	const int32 TagAtLastTestOffset = FWeakObjectPtrSize;
	const int32 ObjectIDOffset      = InternalSettings::bIsWeakObjectPtrWithoutTag ? FWeakObjectPtrSize : FWeakObjectPtrSize + static_cast<int32>(sizeof(int32));

	TPersistentObjectPtr.Properties =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "FWeakObjectPtr",
	            .Name              = "WeakPtr",
	            .Offset            = 0x0,
	            .Size              = FWeakObjectPtrSize,
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(int32),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "int32",
	            .Name              = "TagAtLastTest",
	            .Offset            = TagAtLastTestOffset,
	            .Size              = sizeof(int32),
	            .ArrayDim          = 0x1,
	            .Alignment         = sizeof(int32),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "TObjectID",
	            .Name              = "ObjectID",
	            .Offset            = ObjectIDOffset,
	            .Size              = 0x00,
	            .ArrayDim          = 0x1,
	            .Alignment         = 0x1,
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	if (InternalSettings::bIsWeakObjectPtrWithoutTag)
		TPersistentObjectPtr.Properties.erase(TPersistentObjectPtr.Properties.begin() + 1); // TagAtLast

	TPersistentObjectPtr.Functions =
	    {
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "class UObject*",
	            .NameWithParams = "Get()",
	            .Body =
	                R"({
	return WeakPtr.Get();
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "class UObject*",
	            .NameWithParams = "operator->()",
	            .Body =
	                R"({
	return WeakPtr.Get();
})",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	    };

	GenerateStruct(&TPersistentObjectPtr, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);


	/* class TLazyObjectPtr */
	BasicHpp <<
	    R"(
template<typename UEType>
class TLazyObjectPtr : public TPersistentObjectPtr<FUniqueObjectGuid>
{
public:
	UEType* Get() const
	{
		return static_cast<UEType*>(TPersistentObjectPtr::Get());
	}
	UEType* operator->() const
	{
		return static_cast<UEType*>(TPersistentObjectPtr::Get());
	}
};
)";


	// Start Namespace 'FakeSoftObjectPtr'
	BasicHpp <<
	    R"(
namespace FakeSoftObjectPtr
{
)";

	UEStruct SoftObjectPath = ObjectArray::FindObjectFast<UEStruct>("SoftObjectPath");

	/* if SoftObjectPath doesn't exist just generate FStringAssetReference and call it SoftObjectPath, it's basically the same thing anyways */
	if (!SoftObjectPath)
	{
		/* struct FSoftObjectPtr */
		PredefinedStruct FSoftObjectPath = PredefinedStruct{
		    .UniqueName = "FSoftObjectPath", .Size = 0x10, .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = false, .bIsClass = false, .bIsUnion = false, .Super = nullptr};

		FSoftObjectPath.Properties =
		    {
		        PredefinedMember{
		            .Comment           = "NOT AUTO-GENERATED PROPERTY",
		            .Type              = "class FString",
		            .Name              = "AssetLongPathname",
		            .Offset            = 0x0,
		            .Size              = sizeof(FString),
		            .ArrayDim          = 0x1,
		            .Alignment         = alignof(FString),
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		    };

		GenerateStruct(&FSoftObjectPath, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);
	}
	else /* if SoftObjectPath exists generate a copy of it within this namespace to allow for TSoftObjectPtr declaration (comes before real SoftObjectPath) */
	{
		UEProperty Assetpath = SoftObjectPath.FindMember("AssetPath");

		if (Assetpath && Assetpath.IsA(EClassCastFlags::StructProperty))
			GenerateStruct(Assetpath.Cast<UEStructProperty>().GetUnderlayingStruct(), BasicHpp, BasicCpp, BasicHpp, AssertionsFile);

		GenerateStruct(SoftObjectPath, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);
	}

	// Start Namespace 'FakeSoftObjectPtr'
	BasicHpp << "\n}\n";


	/* struct FSoftObjectPtr */
	BasicHpp <<
	    R"(
class FSoftObjectPtr : public TPersistentObjectPtr<FakeSoftObjectPtr::FSoftObjectPath>
{
};
)";


	/* struct TSoftObjectPtr */
	BasicHpp <<
	    R"(
template<typename UEType>
class TSoftObjectPtr : public FSoftObjectPtr
{
public:
	UEType* Get() const
	{
		return static_cast<UEType*>(TPersistentObjectPtr::Get());
	}
	UEType* operator->() const
	{
		return static_cast<UEType*>(TPersistentObjectPtr::Get());
	}
};
)";

	/* struct TSoftClassPtr */
	BasicHpp <<
	    R"(
template<typename UEType>
class TSoftClassPtr : public FSoftObjectPtr
{
public:
	UEType* Get() const
	{
		return static_cast<UEType*>(TPersistentObjectPtr::Get());
	}
	UEType* operator->() const
	{
		return static_cast<UEType*>(TPersistentObjectPtr::Get());
	}
};
)";

	if constexpr (Utils::Memory::Is32Bit())
		BasicHpp << fmt::format("\n#pragma pack(push, 0x{:X})\n", Utils::Memory::k32BitStructPacking);

	if (MD7::Globals::GSettings.EngineCore.bEnableEncryptedObjectPropertySupport)
	{
		/* struct FEncryptedObjPtr */
		BasicHpp <<
		    R"(
class FEncryptedObjPtr
{
public:
	union
	{
		uint64_t EncryptionIndex : 4;
		uintptr_t Object : 60;
	};
};
)";

		/* struct TEncryptedObjPtr */
		BasicHpp <<
		    R"(
template<typename UEType>
class TEncryptedObjPtr : public FEncryptedObjPtr
{
public:

public:
	UEType* Get()
	{
		return reinterpret_cast<UEType*>(Object);
	}
	const UEType* Get() const
	{
		return reinterpret_cast<const UEType*>(Object);
	}

	UEType* operator->()
	{
		return Get();
	}
	const UEType* operator->() const
	{
		return Get();
	}

	inline operator UEType* ()
	{
		return Get();
	}
	inline operator UEType* () const
	{
		return Get();
	}

public:
	inline bool operator==(const FEncryptedObjPtr& Other) const
	{
		return Object == Other.Object;
	}
	inline bool operator!=(const FEncryptedObjPtr& Other) const
	{
		return Object != Other.Object;
	}

	inline explicit operator bool() const
	{
		return Object != NULL;
	}

public:
	inline uint8_t GetEncryptionIndex() const
	{
		return static_cast<uint8_t>(EncryptionIndex);
	}
};
)";
	}


	/* class FScriptInterface */
	PredefinedStruct FScriptInterface = PredefinedStruct{
	    .UniqueName = "FScriptInterface", .Size = sizeof(void*) + sizeof(void*), .Alignment = alignof(void*), .bUseExplictAlignment = false, .bIsFinal = false, .bIsClass = true, .bIsUnion = false, .Super = nullptr};

	FScriptInterface.Properties =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "UObject*",
	            .Name              = "ObjectPointer",
	            .Offset            = 0x0,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "void*",
	            .Name              = "InterfacePointer",
	            .Offset            = sizeof(void*),
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	FScriptInterface.Functions =
	    {
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "class UObject*",
	            .NameWithParams = "GetObjectRef()",
	            .Body =
	                R"({
	return ObjectPointer;
}
)",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	        PredefinedFunction{
	            .CustomComment  = "",
	            .ReturnType     = "void*",
	            .NameWithParams = "GetInterfaceRef()",
	            .Body =
	                R"({
	return InterfacePointer;
}
)",
	            .bIsStatic     = false,
	            .bIsConst      = true,
	            .bIsBodyInline = true,
	            .bIsCtor       = false},
	    };

	GenerateStruct(&FScriptInterface, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);


	/* class TScriptInterface */
	PredefinedStruct TScriptInterface = PredefinedStruct{
	    .CustomTemplateText   = "template<class InterfaceType>",
	    .UniqueName           = "TScriptInterface",
	    .Size                 = sizeof(void*) * 2,
	    .Alignment            = alignof(void*),
	    .bUseExplictAlignment = false,
	    .bIsFinal             = true,
	    .bIsClass             = true,
	    .bIsUnion             = false,
	    .Super                = &FScriptInterface};

	GenerateStruct(&TScriptInterface, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);


	if (InternalSettings::bUseFProperty)
	{
		// class FFieldPath
		// Use explict alignment for padding
		PredefinedStruct FFieldPath = PredefinedStruct{
		    .UniqueName = "FFieldPath", .Size = MD7::Globals::GInSDKOffsets.FieldPathProperty.SizeOf, .Alignment = alignof(void*), .bUseExplictAlignment = true, .bIsFinal = false, .bIsClass = true, .bIsUnion = false, .Super = nullptr};

		GenerateStruct(&FFieldPath, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);

		/* class TFieldPath */
		PredefinedStruct TFieldPath = PredefinedStruct{
		    .CustomTemplateText   = "template<class PropertyType>",
		    .UniqueName           = "TFieldPath",
		    .Size                 = MD7::Globals::GInSDKOffsets.FieldPathProperty.SizeOf,
		    .Alignment            = alignof(void*),
		    .bUseExplictAlignment = false,
		    .bIsFinal             = true,
		    .bIsClass             = true,
		    .bIsUnion             = false,
		    .Super                = &FFieldPath};

		GenerateStruct(&TFieldPath, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);


		// TOptional
		BasicHpp << R"(

template<typename OptionalType, bool bIsIntrusiveUnsetCheck = false>
class TOptional
{
private:
	template<int32 TypeSize>
	struct OptionalWithBool
	{
		static_assert(TypeSize > 0x0, "TOptional can not store an empty type!");

		uint8 Value[TypeSize];
		bool bIsSet;
	};

private:
	using ValueType = std::conditional_t<bIsIntrusiveUnsetCheck, uint8[sizeof(OptionalType)], OptionalWithBool<sizeof(OptionalType)>>;

private:
	alignas(OptionalType) ValueType StoredValue;

private:
	inline uint8* GetValueBytes()
	{
		if constexpr (!bIsIntrusiveUnsetCheck)
			return StoredValue.Value;
		else
			return StoredValue;
	}

	inline const uint8* GetValueBytes() const
	{
		if constexpr (!bIsIntrusiveUnsetCheck)
			return StoredValue.Value;
		else
			return StoredValue;
	}
public:

	inline OptionalType& GetValueRef()
	{
		return *reinterpret_cast<OptionalType*>(GetValueBytes());
	}

	inline const OptionalType& GetValueRef() const
	{
		return *reinterpret_cast<const OptionalType*>(GetValueBytes());
	}

	inline bool IsSet() const
	{
		if constexpr (!bIsIntrusiveUnsetCheck)
		{
			return StoredValue.bIsSet;
		}
		else
		{
			/* Without a flag the unset state is a value of the type itself; for an object pointer that is null. */
			static_assert(std::is_pointer_v<OptionalType>, "The unset state of this type is not known; read GetValueRef() and test it yourself.");

			return GetValueRef() != nullptr;
		}
	}

	inline explicit operator bool() const
	{
		return IsSet();
	}
};

)";
	} /* End 'if (InternalSettings::bUseFProperty)' */

	const auto ScriptDelegateSize = (FWeakObjectPtrSize + MD7::Globals::GOffsets.FName.SizeOf);

	/* FScriptDelegate */
	PredefinedStruct FScriptDelegate = PredefinedStruct{
	    .UniqueName = "FScriptDelegate", .Size = ScriptDelegateSize, .Alignment = MD7::Globals::GOffsets.FName.Alignment, .bUseExplictAlignment = MD7::Globals::GOffsets.FName.Alignment > static_cast<int32>(alignof(int32)), .bIsFinal = false, .bIsClass = false, .bIsUnion = false, .Super = nullptr};

	FScriptDelegate.Properties =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "FWeakObjectPtr",
	            .Name              = "Object",
	            .Offset            = 0x0,
	            .Size              = FWeakObjectPtrSize,
	            .ArrayDim          = 0x1,
	            .Alignment         = 0x4,
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "FName",
	            .Name              = "FunctionName",
	            .Offset            = FWeakObjectPtrSize,
	            .Size              = MD7::Globals::GOffsets.FName.SizeOf,
	            .ArrayDim          = 0x1,
	            .Alignment         = MD7::Globals::GOffsets.FName.Alignment,
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	    };

	GenerateStruct(&FScriptDelegate, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);


	/* TDelegate */
	PredefinedStruct TDelegate = PredefinedStruct{
	    .CustomTemplateText   = "template<typename FunctionSignature>",
	    .UniqueName           = "TDelegate",
	    .Size                 = MD7::Globals::GInSDKOffsets.DelegateProperty.SizeOf,
	    .Alignment            = 0x4,
	    .bUseExplictAlignment = false,
	    .bIsFinal             = false,
	    .bIsClass             = true,
	    .bIsUnion             = false,
	    .Super                = nullptr};


	GenerateStruct(&TDelegate, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);

	/* TDelegate<Ret(Args...)> */
	PredefinedStruct TDelegateSpezialiation = PredefinedStruct{
	    .CustomTemplateText   = "template<typename Ret, typename... Args>",
	    .UniqueName           = "TDelegate<Ret(Args...)>",
	    .Size                 = MD7::Globals::GInSDKOffsets.DelegateProperty.SizeOf,
	    .Alignment            = 0x1,
	    .bUseExplictAlignment = false,
	    .bIsFinal             = false,
	    .bIsClass             = true,
	    .bIsUnion             = false,
	    .Super                = nullptr};

	TDelegateSpezialiation.Properties =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "FScriptDelegate",
	            .Name              = "BoundFunction",
	            .Offset            = 0x0,
	            .Size              = ScriptDelegateSize,
	            .ArrayDim          = 0x1,
	            .Alignment         = sizeof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF}};

	GenerateStruct(&TDelegateSpezialiation, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);

	/* TMulticastInlineDelegate */
	PredefinedStruct TMulticastInlineDelegate = PredefinedStruct{
	    .CustomTemplateText   = "template<typename FunctionSignature>",
	    .UniqueName           = "TMulticastInlineDelegate",
	    .Size                 = MD7::Globals::GInSDKOffsets.MulticastInlineDelegateProperty.SizeOf,
	    .Alignment            = alignof(TArray<int>),
	    .bUseExplictAlignment = false,
	    .bIsFinal             = false,
	    .bIsClass             = true,
	    .bIsUnion             = false,
	    .Super                = nullptr};

	GenerateStruct(&TMulticastInlineDelegate, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);

	/* TMulticastInlineDelegate<Ret(Args...)> */
	PredefinedStruct TMulticastInlineDelegateSpezialiation = PredefinedStruct{
	    .CustomTemplateText   = "template<typename Ret, typename... Args>",
	    .UniqueName           = "TMulticastInlineDelegate<Ret(Args...)>",
	    .Size                 = 0x0,
	    .Alignment            = 0x1,
	    .bUseExplictAlignment = false,
	    .bIsFinal             = false,
	    .bIsClass             = true,
	    .bIsUnion             = false,
	    .Super                = nullptr};

	TMulticastInlineDelegateSpezialiation.Properties =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "TArray<FScriptDelegate>",
	            .Name              = "InvocationList",
	            .Offset            = static_cast<int32>(MD7::Globals::GInSDKOffsets.MulticastInlineDelegateProperty.SizeOf - sizeof(TArray<int>)),
	            .Size              = sizeof(TArray<int>),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(TArray<int>),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF}};

	GenerateStruct(&TMulticastInlineDelegateSpezialiation, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);

	BasicHpp <<
	    R"(
template<typename EnumType, typename UnderlyingType>
class TFixedSizeEnum
{
private:
	static_assert(std::is_enum_v<EnumType>, "EnumType must be an enum!");
	static_assert(std::is_integral_v<UnderlyingType>, "UnderlyingType must be an integral type!");

public:
	UnderlyingType EnumValue = 0;

public:
	constexpr TFixedSizeEnum() = default;
	constexpr TFixedSizeEnum(const EnumType InEnumValue)
		: EnumValue(static_cast<UnderlyingType>(InEnumValue))
	{
	}

public:
	constexpr TFixedSizeEnum(TFixedSizeEnum&&) = default;
	constexpr TFixedSizeEnum(const TFixedSizeEnum&) = default;

	constexpr TFixedSizeEnum& operator=(TFixedSizeEnum&&) = default;
	constexpr TFixedSizeEnum& operator=(const TFixedSizeEnum&) = default;

public:
	constexpr inline bool operator==(const TFixedSizeEnum Other) const
	{
		return EnumValue == Other.EnumValue;
	}
	constexpr inline bool operator==(const EnumType Other) const
	{
		return EnumValue == static_cast<UnderlyingType>(Other);
	}

	constexpr std::strong_ordering operator<=>(TFixedSizeEnum Other) const
	{
		return EnumValue <=> Other.EnumValue;
	}
	constexpr std::strong_ordering operator<=>(EnumType Other) const
	{
		return EnumValue <=> static_cast<UnderlyingType>(Other);
	}
};

template<typename EnumType>
using T1ByteSignedEnum = TFixedSizeEnum<EnumType, int8>;

template<typename EnumType>
using T2ByteSignedEnum = TFixedSizeEnum<EnumType, int16>;

template<typename EnumType>
using T4ByteSignedEnum = TFixedSizeEnum<EnumType, int32>;

template<typename EnumType>
using T8ByteSignedEnum = TFixedSizeEnum<EnumType, int64>;

template<typename EnumType>
using T1ByteEnum = TFixedSizeEnum<EnumType, uint8>;

template<typename EnumType>
using T2ByteEnum = TFixedSizeEnum<EnumType, uint16>;

template<typename EnumType>
using T4ByteEnum = TFixedSizeEnum<EnumType, uint32>;

template<typename EnumType>
using T8ByteEnum = TFixedSizeEnum<EnumType, uint64>;

)";

	/* UE_ENUM_OPERATORS - enum flag operations */
	BasicHpp <<
	    R"(
#define UE_ENUM_OPERATORS(EEnumClassType)                                                      \
                                                                                        \
	inline constexpr EEnumClassType operator|(EEnumClassType Left, EEnumClassType Right) noexcept   \
	{                                                                                   \
		using T = std::underlying_type_t<EEnumClassType>;                                   \
		return static_cast<EEnumClassType>(                                                 \
		    static_cast<T>(Left) | static_cast<T>(Right));                              \
	}                                                                                   \
                                                                                        \
	inline EEnumClassType& operator|=(EEnumClassType& Left, EEnumClassType Right) noexcept          \
	{                                                                                   \
		using T     = std::underlying_type_t<EEnumClassType>;                               \
		return Left = static_cast<EEnumClassType>(                                          \
		           static_cast<T>(Left) | static_cast<T>(Right));                       \
	}                                                                                   \
                                                                                        \
	inline bool operator&(EEnumClassType Left, EEnumClassType Right) noexcept                   \
	{                                                                                   \
		using T = std::underlying_type_t<EEnumClassType>;                                   \
		return (static_cast<T>(Left) & static_cast<T>(Right)) == static_cast<T>(Right); \
	}                                                                                   \
                                                                                        \
	inline constexpr EEnumClassType operator^(EEnumClassType Left, EEnumClassType Right) noexcept   \
	{                                                                                   \
		using T = std::underlying_type_t<EEnumClassType>;                                   \
		return static_cast<EEnumClassType>(                                                 \
		    static_cast<T>(Left) ^ static_cast<T>(Right));                              \
	}                                                                                   \
                                                                                        \
	inline EEnumClassType& operator^=(EEnumClassType& Left, EEnumClassType Right) noexcept          \
	{                                                                                   \
		using T     = std::underlying_type_t<EEnumClassType>;                               \
		return Left = static_cast<EEnumClassType>(                                          \
		           static_cast<T>(Left) ^ static_cast<T>(Right));                       \
	}                                                                                   \
                                                                                        \
	inline constexpr EEnumClassType operator~(EEnumClassType Value) noexcept                    \
	{                                                                                   \
		using T = std::underlying_type_t<EEnumClassType>;                                   \
		return static_cast<EEnumClassType>(~static_cast<T>(Value));                         \
	}                                                                                   \
                                                                                        \
	template <typename T, std::enable_if_t<std::is_integral_v<T>, int> = 0>             \
	inline EEnumClassType& operator|=(EEnumClassType& Left, T Right) noexcept                   \
	{                                                                                   \
		using U     = std::underlying_type_t<EEnumClassType>;                               \
		return Left = static_cast<EEnumClassType>(                                          \
		           static_cast<U>(Left) | static_cast<U>(Right));                       \
	}                                                                                   \
                                                                                        \
	template <typename T, std::enable_if_t<std::is_integral_v<T>, int> = 0>             \
	inline EEnumClassType& operator^=(EEnumClassType& Left, T Right) noexcept                   \
	{                                                                                   \
		using U     = std::underlying_type_t<EEnumClassType>;                               \
		return Left = static_cast<EEnumClassType>(                                          \
		           static_cast<U>(Left) ^ static_cast<U>(Right));                       \
	}
)";

	/* enum class EObjectFlags */
	BasicHpp <<
	    R"(
enum class EObjectFlags : uint32
{
	NoFlags							= 0x00000000,

	Public							= 0x00000001,
	Standalone						= 0x00000002,
	MarkAsNative					= 0x00000004,
	Transactional					= 0x00000008,
	ClassDefaultObject				= 0x00000010,
	ArchetypeObject					= 0x00000020,
	Transient						= 0x00000040,

	MarkAsRootSet					= 0x00000080,
	TagGarbageTemp					= 0x00000100,

	NeedInitialization				= 0x00000200,
	NeedLoad						= 0x00000400,
	KeepForCooker					= 0x00000800,
	NeedPostLoad					= 0x00001000,
	NeedPostLoadSubobjects			= 0x00002000,
	NewerVersionExists				= 0x00004000,
	BeginDestroyed					= 0x00008000,
	FinishDestroyed					= 0x00010000,

	BeingRegenerated				= 0x00020000,
	DefaultSubObject				= 0x00040000,
	WasLoaded						= 0x00080000,
	TextExportTransient				= 0x00100000,
	LoadCompleted					= 0x00200000,
	InheritableComponentTemplate	= 0x00400000,
	DuplicateTransient				= 0x00800000,
	StrongRefOnFrame				= 0x01000000,
	NonPIEDuplicateTransient		= 0x02000000,
	Dynamic							= 0x04000000,
	WillBeLoaded					= 0x08000000,
	HasExternalPackage				= 0x10000000,

	MirroredGarbage					= 0x40000000,
	AllocatedInSharedPage			= 0x80000000,
};
)";


	/* enum class EFunctionFlags */
	BasicHpp <<
	    R"(
enum class EFunctionFlags : uint32
{
	None							= 0x00000000,

	Final							= 0x00000001,
	RequiredAPI						= 0x00000002,
	BlueprintAuthorityOnly			= 0x00000004, 
	BlueprintCosmetic				= 0x00000008, 
	Net								= 0x00000040,  
	NetReliable						= 0x00000080, 
	NetRequest						= 0x00000100,	
	Exec							= 0x00000200,	
	Native							= 0x00000400,	
	Event							= 0x00000800,   
	NetResponse						= 0x00001000,  
	Static							= 0x00002000,   
	NetMulticast					= 0x00004000,	
	UbergraphFunction				= 0x00008000,  
	MulticastDelegate				= 0x00010000,
	Public							= 0x00020000,	
	Private							= 0x00040000,	
	Protected						= 0x00080000,
	Delegate						= 0x00100000,	
	NetServer						= 0x00200000,	
	HasOutParms						= 0x00400000,	
	HasDefaults						= 0x00800000,
	NetClient						= 0x01000000,
	DLLImport						= 0x02000000,
	BlueprintCallable				= 0x04000000,
	BlueprintEvent					= 0x08000000,
	BlueprintPure					= 0x10000000,	
	EditorOnly						= 0x20000000,	
	Const							= 0x40000000,
	NetValidate						= 0x80000000,

	AllFlags						= 0xFFFFFFFF,
};
)";

	/* enum class EClassFlags */
	BasicHpp <<
	    R"(
enum class EClassFlags : uint32
{
	CLASS_None						= 0x00000000u,
	Abstract						= 0x00000001u,
	DefaultConfig					= 0x00000002u,
	Config							= 0x00000004u,
	Transient						= 0x00000008u,
	Parsed							= 0x00000010u,
	MatchedSerializers				= 0x00000020u,
	ProjectUserConfig				= 0x00000040u,
	Native							= 0x00000080u,
	NoExport						= 0x00000100u,
	NotPlaceable					= 0x00000200u,
	PerObjectConfig					= 0x00000400u,
	ReplicationDataIsSetUp			= 0x00000800u,
	EditInlineNew					= 0x00001000u,
	CollapseCategories				= 0x00002000u,
	Interface						= 0x00004000u,
	CustomConstructor				= 0x00008000u,
	Const							= 0x00010000u,
	LayoutChanging					= 0x00020000u,
	CompiledFromBlueprint			= 0x00040000u,
	MinimalAPI						= 0x00080000u,
	RequiredAPI						= 0x00100000u,
	DefaultToInstanced				= 0x00200000u,
	TokenStreamAssembled			= 0x00400000u,
	HasInstancedReference			= 0x00800000u,
	Hidden							= 0x01000000u,
	Deprecated						= 0x02000000u,
	HideDropDown					= 0x04000000u,
	GlobalUserConfig				= 0x08000000u,
	Intrinsic						= 0x10000000u,
	Constructed						= 0x20000000u,
	ConfigDoNotCheckDefaults		= 0x40000000u,
	NewerVersionExists				= 0x80000000u,
};
)";

	/* enum class EClassCastFlags */
	BasicHpp <<
	    R"(
enum class EClassCastFlags : uint64
{
	None = 0x0000000000000000,

	Field								= 0x0000000000000001,
	Int8Property						= 0x0000000000000002,
	Enum								= 0x0000000000000004,
	Struct								= 0x0000000000000008,
	ScriptStruct						= 0x0000000000000010,
	Class								= 0x0000000000000020,
	ByteProperty						= 0x0000000000000040,
	IntProperty							= 0x0000000000000080,
	FloatProperty						= 0x0000000000000100,
	UInt64Property						= 0x0000000000000200,
	ClassProperty						= 0x0000000000000400,
	UInt32Property						= 0x0000000000000800,
	InterfaceProperty					= 0x0000000000001000,
	NameProperty						= 0x0000000000002000,
	StrProperty							= 0x0000000000004000,
	Property							= 0x0000000000008000,
	ObjectProperty						= 0x0000000000010000,
	BoolProperty						= 0x0000000000020000,
	UInt16Property						= 0x0000000000040000,
	Function							= 0x0000000000080000,
	StructProperty						= 0x0000000000100000,
	ArrayProperty						= 0x0000000000200000,
	Int64Property						= 0x0000000000400000,
	DelegateProperty					= 0x0000000000800000,
	NumericProperty						= 0x0000000001000000,
	MulticastDelegateProperty			= 0x0000000002000000,
	ObjectPropertyBase					= 0x0000000004000000,
	WeakObjectProperty					= 0x0000000008000000,
	LazyObjectProperty					= 0x0000000010000000,
	SoftObjectProperty					= 0x0000000020000000,
	TextProperty						= 0x0000000040000000,
	Int16Property						= 0x0000000080000000,
	DoubleProperty						= 0x0000000100000000,
	SoftClassProperty					= 0x0000000200000000,
	Package								= 0x0000000400000000,
	Level								= 0x0000000800000000,
	Actor								= 0x0000001000000000,
	PlayerController					= 0x0000002000000000,
	Pawn								= 0x0000004000000000,
	SceneComponent						= 0x0000008000000000,
	PrimitiveComponent					= 0x0000010000000000,
	SkinnedMeshComponent				= 0x0000020000000000,
	SkeletalMeshComponent				= 0x0000040000000000,
	Blueprint							= 0x0000080000000000,
	DelegateFunction					= 0x0000100000000000,
	StaticMeshComponent					= 0x0000200000000000,
	MapProperty							= 0x0000400000000000,
	SetProperty							= 0x0000800000000000,
	EnumProperty						= 0x0001000000000000,
	USparseDelegateFunction				= 0x0002000000000000,
	MulticastInlineDelegateProperty	    = 0x0004000000000000,
	MulticastSparseDelegateProperty	    = 0x0008000000000000,
	FieldPathProperty					= 0x0010000000000000,
	LargeWorldCoordinatesRealProperty	= 0x0080000000000000,
	OptionalProperty					= 0x0100000000000000,
	VValueProperty						= 0x0200000000000000,
	VerseVMClass						= 0x0400000000000000,
	VRestValueProperty					= 0x0800000000000000,
	Utf8StrProperty						= 0x1000000000000000,
	AnsiStrProperty						= 0x2000000000000000,
	VCellProperty						= 0x4000000000000000,
};
)";

	/* enum class EPropertyFlags */
	BasicHpp <<
	    R"(
enum class EPropertyFlags : uint64
{
	None								= 0x0000000000000000,

	Edit								= 0x0000000000000001,
	ConstParm							= 0x0000000000000002,
	BlueprintVisible					= 0x0000000000000004,
	ExportObject						= 0x0000000000000008,
	BlueprintReadOnly					= 0x0000000000000010,
	Net									= 0x0000000000000020,
	EditFixedSize						= 0x0000000000000040,
	Parm								= 0x0000000000000080,
	OutParm								= 0x0000000000000100,
	ZeroConstructor						= 0x0000000000000200,
	ReturnParm							= 0x0000000000000400,
	DisableEditOnTemplate 				= 0x0000000000000800,

	Transient							= 0x0000000000002000,
	Config								= 0x0000000000004000,

	DisableEditOnInstance				= 0x0000000000010000,
	EditConst							= 0x0000000000020000,
	GlobalConfig						= 0x0000000000040000,
	InstancedReference					= 0x0000000000080000,	

	DuplicateTransient					= 0x0000000000200000,	
	SubobjectReference					= 0x0000000000400000,	

	SaveGame							= 0x0000000001000000,
	NoClear								= 0x0000000002000000,

	ReferenceParm						= 0x0000000008000000,
	BlueprintAssignable					= 0x0000000010000000,
	Deprecated							= 0x0000000020000000,
	IsPlainOldData						= 0x0000000040000000,
	RepSkip								= 0x0000000080000000,
	RepNotify							= 0x0000000100000000, 
	Interp								= 0x0000000200000000,
	NonTransactional					= 0x0000000400000000,
	EditorOnly							= 0x0000000800000000,
	NoDestructor						= 0x0000001000000000,

	AutoWeak							= 0x0000004000000000,
	ContainsInstancedReference			= 0x0000008000000000,	
	AssetRegistrySearchable				= 0x0000010000000000,
	SimpleDisplay						= 0x0000020000000000,
	AdvancedDisplay						= 0x0000040000000000,
	Protected							= 0x0000080000000000,
	BlueprintCallable					= 0x0000100000000000,
	BlueprintAuthorityOnly				= 0x0000200000000000,
	TextExportTransient					= 0x0000400000000000,
	NonPIEDuplicateTransient			= 0x0000800000000000,
	ExposeOnSpawn						= 0x0001000000000000,
	PersistentInstance					= 0x0002000000000000,
	UObjectWrapper						= 0x0004000000000000, 
	HasGetValueTypeHash					= 0x0008000000000000, 
	NativeAccessSpecifierPublic			= 0x0010000000000000,	
	NativeAccessSpecifierProtected		= 0x0020000000000000,
	NativeAccessSpecifierPrivate		= 0x0040000000000000,	
	SkipSerialization					= 0x0080000000000000, 
};
)";

	/* enum class EClassCastFlags */
	BasicHpp << R"(
UE_ENUM_OPERATORS(EObjectFlags);
UE_ENUM_OPERATORS(EFunctionFlags);
UE_ENUM_OPERATORS(EClassFlags);
UE_ENUM_OPERATORS(EClassCastFlags);
UE_ENUM_OPERATORS(EPropertyFlags);
)";


	/* Write Predefined Structs into Basic.hpp */
	for (const PredefinedStruct& Predefined : PredefinedStructs)
	{
		GenerateStruct(&Predefined, BasicHpp, BasicCpp, BasicHpp, AssertionsFile);
	}


	/* Cyclic dependencies-fixing helper classes */

	// Start Namespace 'CyclicDependencyFixupImpl'
	BasicHpp <<
	    R"(
namespace CyclicDependencyFixupImpl
{
)";

	/* TStructOrderFixup */
	BasicHpp << R"(
/*
* A wrapper for a Byte-Array of padding, that allows for casting to the actual underlaiyng type. Used for undefined structs in cylic headers.
*/
template<typename UnderlayingStructType, int32 Size, int32 Align>
struct alignas(Align) TCylicStructFixup
{
private:
	uint8 Pad[Size];

public:
	      UnderlayingStructType& GetTyped()       { return reinterpret_cast<      UnderlayingStructType&>(*this); }
	const UnderlayingStructType& GetTyped() const { return reinterpret_cast<const UnderlayingStructType&>(*this); }
};
)";
	BasicHpp << R"(
/*
* A wrapper for a Byte-Array of padding, that inherited from UObject allows for casting to the actual underlaiyng type and access to basic UObject functionality. For cyclic classes.
*/
template<typename UnderlayingClassType, int32 Size, int32 Align = sizeof(void*), class BaseClassType = class UObject>
struct alignas(Align) TCyclicClassFixup : public BaseClassType
{
private:
	uint8 Pad[Size];

public:
	UnderlayingClassType*       GetTyped()       { return reinterpret_cast<      UnderlayingClassType*>(this); }
	const UnderlayingClassType* GetTyped() const { return reinterpret_cast<const UnderlayingClassType*>(this); }
};

)";

	BasicHpp << "}\n\n";
	// End Namespace 'CyclicDependencyFixupImpl'


	BasicHpp << R"(
template<typename UnderlayingStructType, int32 Size, int32 Align>
using TStructCycleFixup = CyclicDependencyFixupImpl::TCylicStructFixup<UnderlayingStructType, Size, Align>;


template<typename UnderlayingClassType, int32 Size, int32 Align = 0x8>
using TObjectBasedCycleFixup = CyclicDependencyFixupImpl::TCyclicClassFixup<UnderlayingClassType, Size, Align, class UObject>;

template<typename UnderlayingClassType, int32 Size, int32 Align = 0x8>
using TActorBasedCycleFixup = CyclicDependencyFixupImpl::TCyclicClassFixup<UnderlayingClassType, Size, Align, class AActor>;
)";


	WriteFileEnd(BasicHpp, EFileType::BasicHpp);
	WriteFileEnd(BasicCpp, EFileType::BasicCpp);
}


/* See https://github.com/Fischsalat/UnrealContainers/blob/master/UnrealContainers/UnrealContainersNoAlloc.h */
void CppGenerator::GenerateUnrealContainers(StreamType& UEContainersHeader)
{
	WriteFileHead(UEContainersHeader, nullptr, EFileType::UnrealContainers, "Container implementations with iterators. See https://github.com/Fischsalat/UnrealContainers", "#include <string>\n#include <stdexcept>\n#include <iostream>\n#include <optional>\n#include \"UtfN.hpp\"");


	UEContainersHeader << R"(
#ifndef IMPORT_CPP_SDK_INTO_IDA
namespace UC
#endif // IMPORT_CPP_SDK_INTO_IDA
{
)";
	UEContainersHeader << (InternalSettings::bUseChar16String ? "\ttypedef char16_t TCHAR;\n" : "\ttypedef wchar_t TCHAR;\n");
	UEContainersHeader << R"(
	typedef int8_t  int8;
	typedef int16_t int16;
	typedef int32_t int32;
	typedef int64_t int64;

	typedef uint8_t  uint8;
	typedef uint16_t uint16;
	typedef uint32_t uint32;
	typedef uint64_t uint64;

	template<typename ArrayElementType>
	class TArray;

	template<typename SparseArrayElementType>
	class TSparseArray;

	template<typename SetElementType>
	class TSet;

	template<typename KeyElementType, typename ValueElementType>
	class TMap;

	template<typename KeyElementType, typename ValueElementType>
	class TPair;

	namespace Iterators
	{
		class FSetBitIterator;

		template<typename ArrayType>
		class TArrayIterator;

		template<class ContainerType>
		class TContainerIterator;

		template<typename SparseArrayElementType>
		using TSparseArrayIterator = TContainerIterator<TSparseArray<SparseArrayElementType>>;

		template<typename SetElementType>
		using TSetIterator = TContainerIterator<TSet<SetElementType>>;

		template<typename KeyElementType, typename ValueElementType>
		using TMapIterator = TContainerIterator<TMap<KeyElementType, ValueElementType>>;
	}


	namespace ContainerImpl
	{
		namespace HelperFunctions
		{
			inline uint32 FloorLog2(uint32 Value)
			{
				uint32 pos = 0;
				if (Value >= 1 << 16) { Value >>= 16; pos += 16; }
				if (Value >= 1 << 8) { Value >>= 8; pos += 8; }
				if (Value >= 1 << 4) { Value >>= 4; pos += 4; }
				if (Value >= 1 << 2) { Value >>= 2; pos += 2; }
				if (Value >= 1 << 1) { pos += 1; }
				return pos;
			}

			inline uint32 CountLeadingZeros(uint32 Value)
			{
				if (Value == 0)
					return 32;

				return 31 - FloorLog2(Value);
			}
		}

		template<int32 Size, uint32 Alignment>
		struct TAlignedBytes
		{
			alignas(Alignment) uint8 Pad[Size];
		};

		template<uint32 NumInlineElements>
		class TInlineAllocator
		{
		public:
			template<typename ElementType>
			class ForElementType
			{
			private:
				static constexpr int32 ElementSize = sizeof(ElementType);
				static constexpr int32 ElementAlign = alignof(ElementType);

				static constexpr int32 InlineDataSizeBytes = NumInlineElements * ElementSize;

			private:
				TAlignedBytes<ElementSize, ElementAlign> InlineData[NumInlineElements];
				ElementType* SecondaryData;

			public:
				ForElementType()
					: InlineData{}, SecondaryData(nullptr)
				{
				}

				ForElementType(ForElementType&&) = default;
				ForElementType(const ForElementType&) = default;

			public:
				ForElementType& operator=(ForElementType&&) = default;
				ForElementType& operator=(const ForElementType&) = default;

			public:
				inline const ElementType* GetAllocation() const { return SecondaryData ? SecondaryData : reinterpret_cast<const ElementType*>(&InlineData); }

				inline uint32 GetNumInlineBytes() const { return NumInlineElements; }
			};
		};

		class FBitArray
		{
		protected:
			static constexpr int32 NumBitsPerDWORD = 32;
			static constexpr int32 NumBitsPerDWORDLogTwo = 5;

		private:
			TInlineAllocator<4>::ForElementType<int32> Data;
			int32 NumBits;
			int32 MaxBits;

		public:
			FBitArray()
				: NumBits(0), MaxBits(Data.GetNumInlineBytes() * NumBitsPerDWORD)
			{
			}

			FBitArray(const FBitArray&) = default;

			FBitArray(FBitArray&&) = default;

		public:
			FBitArray& operator=(FBitArray&&) = default;

			FBitArray& operator=(const FBitArray& Other) = default;

		private:
			inline void VerifyIndex(int32 Index) const { if (!IsValidIndex(Index)) throw std::out_of_range("Index was out of range!"); }

		public:
			inline int32 Num() const { return NumBits; }
			inline int32 Max() const { return MaxBits; }

			inline const uint32* GetData() const { return reinterpret_cast<const uint32*>(Data.GetAllocation()); }

			inline bool IsValidIndex(int32 Index) const { return Index >= 0 && Index < NumBits; }

			inline bool IsValid() const { return GetData() && NumBits > 0; }

		public:
			inline bool operator[](int32 Index) const { VerifyIndex(Index); return GetData()[Index / NumBitsPerDWORD] & (1 << (Index & (NumBitsPerDWORD - 1))); }

			inline bool operator==(const FBitArray& Other) const { return NumBits == Other.NumBits && GetData() == Other.GetData(); }
			inline bool operator!=(const FBitArray& Other) const { return NumBits != Other.NumBits || GetData() != Other.GetData(); }

		public:
			friend Iterators::FSetBitIterator begin(const FBitArray& Array);
			friend Iterators::FSetBitIterator end  (const FBitArray& Array);
		};

		template<typename SparseArrayType>
		union TSparseArrayElementOrFreeListLink
		{
			SparseArrayType ElementData;

			struct
			{
				int32 PrevFreeIndex;
				int32 NextFreeIndex;
			};
		};

		template<typename SetType>
		class SetElement
		{
		public:
			friend class TSet<SetType>;

		private:
			SetType Value;
			int32 HashNextId;
			int32 HashIndex;
		};
	}


	template <typename KeyType, typename ValueType>
	class TPair
	{
	public:
		KeyType First;
		ValueType Second;

	public:
		TPair(KeyType Key, ValueType Value)
			: First(Key), Second(Value)
		{
		}

	public:
		inline       KeyType& Key()       { return First; }
		inline const KeyType& Key() const { return First; }

		inline       ValueType& Value()       { return Second; }
		inline const ValueType& Value() const { return Second; }
	};

	template<typename ArrayElementType>
	class TArray
	{
	private:
		template<typename AllocatedArrayElementType>
		friend class TAllocatedArray;

		template<typename SparseArrayElementType>
		friend class TSparseArray;

	protected:
		static constexpr uint64 ElementAlign = alignof(ArrayElementType);
		static constexpr uint64 ElementSize = sizeof(ArrayElementType);

	protected:
		ArrayElementType* Data;
		int32 NumElements;
		int32 MaxElements;

	public:
		TArray()
			: TArray(nullptr, 0, 0)
		{
		}

		TArray(ArrayElementType* Data, int32 NumElements, int32 MaxElements)
			: Data(Data), NumElements(NumElements), MaxElements(MaxElements)
		{
		}

		TArray(const TArray&) = default;

		TArray(TArray&&) = default;

	public:
		TArray& operator=(TArray&&) = default;
		TArray& operator=(const TArray&) = default;

	private:
		inline int32 GetSlack() const { return MaxElements - NumElements; }

		inline void VerifyIndex(int32 Index) const { if (!IsValidIndex(Index)) throw std::out_of_range("Index was out of range!"); }

		inline       ArrayElementType& GetUnsafe(int32 Index)       { return Data[Index]; }
		inline const ArrayElementType& GetUnsafe(int32 Index) const { return Data[Index]; }

	public:
		/* Adds to the array if there is still space for one more element */
		inline bool Add(const ArrayElementType& Element)
		{
			if (GetSlack() <= 0)
				return false;

			Data[NumElements] = Element;
			NumElements++;

			return true;
		}

		inline bool Remove(int32 Index)
		{
			if (!IsValidIndex(Index))
				return false;

			NumElements--;

			for (int i = Index; i < NumElements; i++)
			{
				/* NumElements was decremented, acessing i + 1 is safe */
				Data[i] = Data[i + 1];
			}

			return true;
		}

		inline void Clear()
		{
			NumElements = 0;

			if (Data)
				memset(Data, 0, NumElements * ElementSize);
		}

    public:
        template<typename OtherType>
        inline std::optional<ArrayElementType> Find(const OtherType& ElementToSearch, bool(*IsEqual)(const ArrayElementType&, const OtherType&)) const
        {
            for (const auto& Element : *this)
            {
                if (IsEqual(Element, ElementToSearch))
                    return Element;
            }

            return {};
        }

        inline std::optional<ArrayElementType> Find(const ArrayElementType& ElementToSearch) const
            requires std::equality_comparable<ArrayElementType>
        {
            for (const auto& Element : *this)
            {
                if (Element == ElementToSearch)
                    return Element;
            }

            return {};
        }

        template<typename OtherType>
        inline bool Contains(const OtherType& ElementToSearch,     bool(*IsEqual)(const ArrayElementType&, const OtherType&)) const
        {
            return Find<OtherType>(ElementToSearch, IsEqual).has_value();
        }

        inline bool Contains(const ArrayElementType& ElementToSearch) const
            requires std::equality_comparable<ArrayElementType>
        {
            return Find(ElementToSearch).has_value();
        }

	public:
		inline int32 Num() const { return NumElements; }
		inline int32 Max() const { return MaxElements; }

		inline const ArrayElementType* GetDataPtr() const { return Data; }

		inline bool IsValidIndex(int32 Index) const { return Data && Index >= 0 && Index < NumElements; }

		inline bool IsValid() const { return Data && NumElements > 0 && MaxElements >= NumElements; }

	public:
		inline       ArrayElementType& operator[](int32 Index)       { VerifyIndex(Index); return Data[Index]; }
		inline const ArrayElementType& operator[](int32 Index) const { VerifyIndex(Index); return Data[Index]; }

		inline bool operator==(const TArray<ArrayElementType>& Other) const { return Data == Other.Data; }
		inline bool operator!=(const TArray<ArrayElementType>& Other) const { return Data != Other.Data; }

		inline explicit operator bool() const { return IsValid(); };

	public:
		template<typename T> friend Iterators::TArrayIterator<T> begin(const TArray& Array);
		template<typename T> friend Iterators::TArrayIterator<T> end  (const TArray& Array);
	};

)";

	UEContainersHeader << R"(
	class FString : public TArray<TCHAR>
	{
	public:
		friend std::ostream& operator<<(std::ostream& Stream, const FString& Str) { return Stream << Str.ToString(); }

	public:
		using TArray::TArray;

		FString(const TCHAR* Str)
		{
			const uint32 NullTerminatedLength = static_cast<uint32>(std::char_traits<TCHAR>::length(Str) + 0x1);

			Data = const_cast<TCHAR*>(Str);
			NumElements = NullTerminatedLength;
			MaxElements = NullTerminatedLength;
		}

		FString(TCHAR* Str, int32 Num, int32 Max)
		{
			Data = Str;
			NumElements = Num;
			MaxElements = Max;
		}

	public:
		inline std::string ToString() const
		{
			if (*this)
			{
				if constexpr (sizeof(TCHAR) == 2)
					return UtfN::Utf16StringToUtf8String<std::string>(reinterpret_cast<const char16_t*>(Data), NumElements - 1);
				else
					return UtfN::Utf32StringToUtf8String<std::string>(reinterpret_cast<const char32_t*>(Data), NumElements - 1);
			}

			return "";
		}

		inline std::wstring ToWString() const
		{
			if (*this)
			{
				if constexpr (sizeof(TCHAR) == sizeof(wchar_t))
					return std::wstring(reinterpret_cast<const wchar_t*>(Data), NumElements - 1);
				
				else if constexpr (sizeof(TCHAR) == 2)
				{
					// TCHAR=2, wchar_t=4: convert UTF-16 to UTF-32
					const std::u16string u16(reinterpret_cast<const char16_t*>(Data), NumElements - 1);
					const std::u32string u32 = UtfN::Utf16StringToUtf32String<std::u32string>(u16);
					return std::wstring(reinterpret_cast<const wchar_t*>(u32.data()), u32.size());
				}
				else
				{
					// TCHAR=4, wchar_t=2: convert UTF-32 to UTF-16
					const std::u32string u32(reinterpret_cast<const char32_t*>(Data), NumElements - 1);
					return UtfN::Utf32StringToUtf16String<std::wstring>(u32);
				}
			}

			return L"";
		}

	public:
		inline       TCHAR* CStr()        { return Data; }
		inline const TCHAR* CStr()  const { return Data; }
		inline       TCHAR* GetData()       { return Data; }
		inline const TCHAR* GetData() const { return Data; }

	public:
		inline bool operator==(const FString& Other) const { return Other ? NumElements == Other.NumElements && std::char_traits<TCHAR>::compare(Data, Other.Data, NumElements - 1) == 0 : false; }
		inline bool operator!=(const FString& Other) const { return Other ? NumElements != Other.NumElements || std::char_traits<TCHAR>::compare(Data, Other.Data, NumElements - 1) != 0 : true; }
	};
)";

	UEContainersHeader << R"(

	// Utf8String that assumes C-APIs (strlen, strcmp) behaviour works for char8_t like Ansi strings, execept it's counting/comparing bytes not characters.
	class FUtf8String : public TArray<char8_t>
	{
	public:
		friend std::ostream& operator<<(std::ostream& Stream, const FUtf8String& Str) { return Stream << Str.ToString(); }

	private:
		inline const char* GetDataAsConstCharPtr() const
		{
			return reinterpret_cast<const char*>(Data);
		}

	public:
		using TArray::TArray;

		FUtf8String(const char8_t* Str)
		{
			Data = const_cast<char8_t*>(Str);

			const uint32 NullTerminatedLength = static_cast<uint32>(strlen(GetDataAsConstCharPtr()) + 0x1);

			NumElements = NullTerminatedLength;
			MaxElements = NullTerminatedLength;
		}

		FUtf8String(char8_t* Str, int32 Num, int32 Max)
		{
			Data = Str;
			NumElements = Num;
			MaxElements = Max;
		}

	public:
		inline std::string ToString() const
		{
			if (*this)
			{
				return std::string(GetDataAsConstCharPtr(), NumElements - 1); // Exclude null-terminator
			}

			return "";
		}

		inline std::wstring ToWString() const
		{
			if (*this)
				return UtfN::StringToWString<std::string>(ToString()); // Exclude null-terminator

			return L"";
		}

	public:
		inline       char8_t* CStr()       { return Data; }
		inline const char8_t* CStr() const { return Data; }

	public:
		inline bool operator==(const FUtf8String& Other) const { return Other ? NumElements == Other.NumElements && strcmp(GetDataAsConstCharPtr(), Other.GetDataAsConstCharPtr()) == 0 : false; }
		inline bool operator!=(const FUtf8String& Other) const { return Other ? NumElements != Other.NumElements || strcmp(GetDataAsConstCharPtr(), Other.GetDataAsConstCharPtr()) != 0 : true; }
	};

	class FAnsiString : public TArray<char>
	{
	public:
		friend std::ostream& operator<<(std::ostream& Stream, const FAnsiString& Str) { return Stream << Str.ToString(); }

	public:
		using TArray::TArray;

		FAnsiString(const char* Str)
		{
			const uint32 NullTerminatedLength = static_cast<uint32>(strlen(Str) + 0x1);

			Data = const_cast<char*>(Str);
			NumElements = NullTerminatedLength;
			MaxElements = NullTerminatedLength;
		}

		FAnsiString(char* Str, int32 Num, int32 Max)
		{
			Data = Str;
			NumElements = Num;
			MaxElements = Max;
		}

	public:
		inline std::string ToString() const
		{
			if (*this)
			{
				return std::string(Data, NumElements - 1); // Exclude null-terminator
			}

			return "";
		}

		inline std::wstring ToWString() const
		{
			if (*this)
				return UtfN::StringToWString<std::string>(ToString()); // Exclude null-terminator

			return L"";
		}

	public:
		inline       char* CStr() { return Data; }
		inline const char* CStr() const { return Data; }

	public:
		inline bool operator==(const FAnsiString& Other) const { return Other ? NumElements == Other.NumElements && strcmp(Data, Other.Data) == 0 : false; }
		inline bool operator!=(const FAnsiString& Other) const { return Other ? NumElements != Other.NumElements || strcmp(Data, Other.Data) != 0 : true; }
	};


	/*
	* Class to allow construction of a TArray, that uses c-style standard-library memory allocation.
	* 
	* Useful for calling functions that expect a buffer of a certain size and do not reallocate that buffer.
	* This avoids leaking memory, if the array would otherwise be allocated by the engine, and couldn't be freed without FMemory-functions.
	*/
	template<typename ArrayElementType>
	class TAllocatedArray : public TArray<ArrayElementType>
	{
	public:
		TAllocatedArray() = delete;

	public:
		TAllocatedArray(int32 Size)
		{
			this->Data = static_cast<ArrayElementType*>(calloc(1, Size * sizeof(ArrayElementType)));
			this->NumElements = 0x0;
			this->MaxElements = Size;
		}

		~TAllocatedArray()
		{
			if (this->Data)
				free(this->Data);

			this->NumElements = 0x0;
			this->MaxElements = 0x0;
		}

	public:
		inline operator       TArray<ArrayElementType>()       { return *reinterpret_cast<      TArray<ArrayElementType>*>(this); }
		inline operator const TArray<ArrayElementType>() const { return *reinterpret_cast<const TArray<ArrayElementType>*>(this); }
	};

	/*
	* Class to allow construction of an FString, that uses c-style standard-library memory allocation.
	*
	* Useful for calling functions that expect a buffer of a certain size and do not reallocate that buffer.
	* This avoids leaking memory, if the array would otherwise be allocated by the engine, and couldn't be freed without FMemory-functions.
	*/
)";

	UEContainersHeader << R"(
	class FAllocatedString : public FString
	{
	public:
		FAllocatedString() = delete;

	public:
		FAllocatedString(int32 Size)
		{
			Data = static_cast<TCHAR*>(calloc(1, Size * sizeof(TCHAR)));
			NumElements = 0x0;
			MaxElements = Size;
		}

		~FAllocatedString()
		{
			if (Data)
				free(Data);

			NumElements = 0x0;
			MaxElements = 0x0;
		}

	public:
#if (defined(__CLANG__) || defined(__GNUC__))
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wclass-conversion"
		inline operator       FString()       { return *reinterpret_cast<      FString*>(this); }
		inline operator const FString() const { return *reinterpret_cast<const FString*>(this); }
#pragma GCC diagnostic pop
#endif
	};
)";


	UEContainersHeader << R"(
	template<typename SparseArrayElementType>
	class TSparseArray
	{
	private:
		static constexpr uint32 ElementAlign = alignof(SparseArrayElementType);
		static constexpr uint32 ElementSize = sizeof(SparseArrayElementType);

	private:
		using FElementOrFreeListLink = ContainerImpl::TSparseArrayElementOrFreeListLink<ContainerImpl::TAlignedBytes<ElementSize, ElementAlign>>;

	private:
		TArray<FElementOrFreeListLink> Data;
		ContainerImpl::FBitArray AllocationFlags;
		int32 FirstFreeIndex;
		int32 NumFreeIndices;

	public:
		TSparseArray()
			: FirstFreeIndex(-1), NumFreeIndices(0)
		{
		}

		TSparseArray(TSparseArray&&) = default;
		TSparseArray(const TSparseArray&) = default;

	public:
		TSparseArray& operator=(TSparseArray&&) = default;
		TSparseArray& operator=(const TSparseArray&) = default;

	private:
		inline void VerifyIndex(int32 Index) const { if (!IsValidIndex(Index)) throw std::out_of_range("Index was out of range!"); }

	public:
		inline int32 NumAllocated() const { return Data.Num(); }

		inline int32 Num() const { return NumAllocated() - NumFreeIndices; }
		inline int32 Max() const { return Data.Max(); }

		inline bool IsValidIndex(int32 Index) const { return Data.IsValidIndex(Index) && AllocationFlags[Index]; }

		inline bool IsValid() const { return Data.IsValid() && AllocationFlags.IsValid(); }

	public:
		const ContainerImpl::FBitArray& GetAllocationFlags() const { return AllocationFlags; }

	public:
		inline       SparseArrayElementType& operator[](int32 Index)       { VerifyIndex(Index); return *reinterpret_cast<SparseArrayElementType*>(&Data.GetUnsafe(Index).ElementData); }
		inline const SparseArrayElementType& operator[](int32 Index) const { VerifyIndex(Index); return *reinterpret_cast<const SparseArrayElementType*>(&Data.GetUnsafe(Index).ElementData); }

		inline bool operator==(const TSparseArray<SparseArrayElementType>& Other) const { return Data == Other.Data; }
		inline bool operator!=(const TSparseArray<SparseArrayElementType>& Other) const { return Data != Other.Data; }

	public:
		template<typename T> friend Iterators::TSparseArrayIterator<T> begin(const TSparseArray& Array);
		template<typename T> friend Iterators::TSparseArrayIterator<T> end  (const TSparseArray& Array);
	};

	template<typename SetElementType>
	class TSet
	{
	private:
		static constexpr uint32 ElementAlign = alignof(SetElementType);
		static constexpr uint32 ElementSize = sizeof(SetElementType);

	private:
		using SetDataType = ContainerImpl::SetElement<SetElementType>;
		using HashType = ContainerImpl::TInlineAllocator<1>::ForElementType<int32>;

	private:
		TSparseArray<SetDataType> Elements;
		HashType Hash;
		int32 HashSize;

	public:
		TSet()
			: HashSize(0)
		{
		}

		TSet(TSet&&) = default;
		TSet(const TSet&) = default;

	public:
		TSet& operator=(TSet&&) = default;
		TSet& operator=(const TSet&) = default;

	private:
		inline void VerifyIndex(int32 Index) const { if (!IsValidIndex(Index)) throw std::out_of_range("Index was out of range!"); }

	public:
		inline int32 NumAllocated() const { return Elements.NumAllocated(); }

		inline int32 Num() const { return Elements.Num(); }
		inline int32 Max() const { return Elements.Max(); }

		inline bool IsValidIndex(int32 Index) const { return Elements.IsValidIndex(Index); }

		inline bool IsValid() const { return Elements.IsValid(); }

	public:
		const ContainerImpl::FBitArray& GetAllocationFlags() const { return Elements.GetAllocationFlags(); }

	public:
		inline       SetElementType& operator[] (int32 Index)       { return Elements[Index].Value; }
		inline const SetElementType& operator[] (int32 Index) const { return Elements[Index].Value; }

		inline bool operator==(const TSet<SetElementType>& Other) const { return Elements == Other.Elements; }
		inline bool operator!=(const TSet<SetElementType>& Other) const { return Elements != Other.Elements; }

	public:
		template<typename T> friend Iterators::TSetIterator<T> begin(const TSet& Set);
		template<typename T> friend Iterators::TSetIterator<T> end  (const TSet& Set);
	};

	template<typename KeyElementType, typename ValueElementType>
	class TMap
	{
	public:
		using ElementType = TPair<KeyElementType, ValueElementType>;

	private:
		TSet<ElementType> Elements;

	private:
		inline void VerifyIndex(int32 Index) const { if (!IsValidIndex(Index)) throw std::out_of_range("Index was out of range!"); }

	public:
		inline int32 NumAllocated() const { return Elements.NumAllocated(); }

		inline int32 Num() const { return Elements.Num(); }
		inline int32 Max() const { return Elements.Max(); }

		inline bool IsValidIndex(int32 Index) const { return Elements.IsValidIndex(Index); }

		inline bool IsValid() const { return Elements.IsValid(); }

	public:
		const ContainerImpl::FBitArray& GetAllocationFlags() const { return Elements.GetAllocationFlags(); }

	public:
		inline decltype(auto) Find(const KeyElementType& Key, bool(*Equals)(const KeyElementType& LeftKey, const KeyElementType& RightKey))
		{
			for (auto It = begin(*this); It != end(*this); ++It)
			{
				if (Equals(It->Key(), Key))
					return It;
			}
		
			return end(*this);
		}

	public:
		inline       ElementType& operator[] (int32 Index)       { return Elements[Index]; }
		inline const ElementType& operator[] (int32 Index) const { return Elements[Index]; }

		inline bool operator==(const TMap<KeyElementType, ValueElementType>& Other) const { return Elements == Other.Elements; }
		inline bool operator!=(const TMap<KeyElementType, ValueElementType>& Other) const { return Elements != Other.Elements; }

	public:
		template<typename KeyType, typename ValueType> friend Iterators::TMapIterator<KeyType, ValueType> begin(const TMap& Map);
		template<typename KeyType, typename ValueType> friend Iterators::TMapIterator<KeyType, ValueType> end  (const TMap& Map);
	};

	/*
	* Compact hash containers, used for TSet/TMap by engines that enable them: the elements are stored densely
	* like a TArray's, followed by their hash in the same allocation. Read them as arrays of elements.
	*/
	template<typename SetElementType>
	class TCompactSet : public TArray<SetElementType>
	{
	};

	template<typename KeyElementType, typename ValueElementType>
	class TCompactMap : public TArray<TPair<KeyElementType, ValueElementType>>
	{
	};

	namespace Iterators
	{
		class FRelativeBitReference
		{
		protected:
			static constexpr int32 NumBitsPerDWORD = 32;
			static constexpr int32 NumBitsPerDWORDLogTwo = 5;

		public:
			inline explicit FRelativeBitReference(int32 BitIndex)
				: WordIndex(BitIndex >> NumBitsPerDWORDLogTwo)
				, Mask(1 << (BitIndex & (NumBitsPerDWORD - 1)))
			{
			}

			int32  WordIndex;
			uint32 Mask;
		};

		class FSetBitIterator : public FRelativeBitReference
		{
		private:
			const ContainerImpl::FBitArray& Array;

			uint32 UnvisitedBitMask;
			int32 CurrentBitIndex;
			int32 BaseBitIndex;

		public:
			explicit FSetBitIterator(const ContainerImpl::FBitArray& InArray, int32 StartIndex = 0)
				: FRelativeBitReference(StartIndex)
				, Array(InArray)
				, UnvisitedBitMask((~0U) << (StartIndex & (NumBitsPerDWORD - 1)))
				, CurrentBitIndex(StartIndex)
				, BaseBitIndex(StartIndex & ~(NumBitsPerDWORD - 1))
			{
				if (StartIndex != Array.Num())
					FindFirstSetBit();
			}

		public:
			inline FSetBitIterator& operator++()
			{
				UnvisitedBitMask &= ~this->Mask;

				FindFirstSetBit();

				return *this;
			}

			inline explicit operator bool() const { return CurrentBitIndex < Array.Num(); }

			inline bool operator==(const FSetBitIterator& Rhs) const { return CurrentBitIndex == Rhs.CurrentBitIndex && &Array == &Rhs.Array; }
			inline bool operator!=(const FSetBitIterator& Rhs) const { return CurrentBitIndex != Rhs.CurrentBitIndex || &Array != &Rhs.Array; }

		public:
			inline int32 GetIndex() { return CurrentBitIndex; }

			void FindFirstSetBit()
			{
				const uint32* ArrayData = Array.GetData();
				const int32   ArrayNum = Array.Num();
				const int32   LastWordIndex = (ArrayNum - 1) / NumBitsPerDWORD;

				uint32 RemainingBitMask = ArrayData[this->WordIndex] & UnvisitedBitMask;
				while (!RemainingBitMask)
				{
					++this->WordIndex;
					BaseBitIndex += NumBitsPerDWORD;
					if (this->WordIndex > LastWordIndex)
					{
						CurrentBitIndex = ArrayNum;
						return;
					}

					RemainingBitMask = ArrayData[this->WordIndex];
					UnvisitedBitMask = ~0;
				}

				const uint32 NewRemainingBitMask = RemainingBitMask & (RemainingBitMask - 1);

				this->Mask = NewRemainingBitMask ^ RemainingBitMask;

				CurrentBitIndex = BaseBitIndex + NumBitsPerDWORD - 1 - ContainerImpl::HelperFunctions::CountLeadingZeros(this->Mask);

				if (CurrentBitIndex > ArrayNum)
					CurrentBitIndex = ArrayNum;
			}
		};

		template<typename ArrayType>
		class TArrayIterator
		{
		private:
			TArray<ArrayType>& IteratedArray;
			int32 Index;

		public:
			TArrayIterator(const TArray<ArrayType>& Array, int32 StartIndex = 0x0)
				: IteratedArray(const_cast<TArray<ArrayType>&>(Array)), Index(StartIndex)
			{
			}

		public:
			inline int32 GetIndex() { return Index; }

			inline int32 IsValid() { return IteratedArray.IsValidIndex(GetIndex()); }

		public:
			inline TArrayIterator& operator++() { ++Index; return *this; }
			inline TArrayIterator& operator--() { --Index; return *this; }

			inline       ArrayType& operator*()       { return IteratedArray[GetIndex()]; }
			inline const ArrayType& operator*() const { return IteratedArray[GetIndex()]; }

			inline       ArrayType* operator->()       { return &IteratedArray[GetIndex()]; }
			inline const ArrayType* operator->() const { return &IteratedArray[GetIndex()]; }

			inline bool operator==(const TArrayIterator& Other) const { return &IteratedArray == &Other.IteratedArray && Index == Other.Index; }
			inline bool operator!=(const TArrayIterator& Other) const { return &IteratedArray != &Other.IteratedArray || Index != Other.Index; }
		};

		template<class ContainerType>
		class TContainerIterator
		{
		private:
			ContainerType& IteratedContainer;
			FSetBitIterator BitIterator;

		public:
			TContainerIterator(const ContainerType& Container, const ContainerImpl::FBitArray& BitArray, int32 StartIndex = 0x0)
				: IteratedContainer(const_cast<ContainerType&>(Container)), BitIterator(BitArray, StartIndex)
			{
			}

		public:
			inline int32 GetIndex() { return BitIterator.GetIndex(); }

			inline int32 IsValid() { return IteratedContainer.IsValidIndex(GetIndex()); }

		public:
			inline TContainerIterator& operator++() { ++BitIterator; return *this; }

			inline       auto& operator*()       { return IteratedContainer[GetIndex()]; }
			inline const auto& operator*() const { return IteratedContainer[GetIndex()]; }

			inline       auto* operator->()       { return &IteratedContainer[GetIndex()]; }
			inline const auto* operator->() const { return &IteratedContainer[GetIndex()]; }

			inline bool operator==(const TContainerIterator& Other) const { return &IteratedContainer == &Other.IteratedContainer && BitIterator == Other.BitIterator; }
			inline bool operator!=(const TContainerIterator& Other) const { return &IteratedContainer != &Other.IteratedContainer || BitIterator != Other.BitIterator; }
		};
	}

	inline Iterators::FSetBitIterator begin(const ContainerImpl::FBitArray& Array) { return Iterators::FSetBitIterator(Array, 0); }
	inline Iterators::FSetBitIterator end  (const ContainerImpl::FBitArray& Array) { return Iterators::FSetBitIterator(Array, Array.Num()); }

	template<typename T> inline Iterators::TArrayIterator<T> begin(const TArray<T>& Array) { return Iterators::TArrayIterator<T>(Array, 0); }
	template<typename T> inline Iterators::TArrayIterator<T> end  (const TArray<T>& Array) { return Iterators::TArrayIterator<T>(Array, Array.Num()); }

	template<typename T> inline Iterators::TSparseArrayIterator<T> begin(const TSparseArray<T>& Array) { return Iterators::TSparseArrayIterator<T>(Array, Array.GetAllocationFlags(), 0); }
	template<typename T> inline Iterators::TSparseArrayIterator<T> end  (const TSparseArray<T>& Array) { return Iterators::TSparseArrayIterator<T>(Array, Array.GetAllocationFlags(), Array.NumAllocated()); }

	template<typename T> inline Iterators::TSetIterator<T> begin(const TSet<T>& Set) { return Iterators::TSetIterator<T>(Set, Set.GetAllocationFlags(), 0); }
	template<typename T> inline Iterators::TSetIterator<T> end  (const TSet<T>& Set) { return Iterators::TSetIterator<T>(Set, Set.GetAllocationFlags(), Set.NumAllocated()); }

	template<typename T0, typename T1> inline Iterators::TMapIterator<T0, T1> begin(const TMap<T0, T1>& Map) { return Iterators::TMapIterator<T0, T1>(Map, Map.GetAllocationFlags(), 0); }
	template<typename T0, typename T1> inline Iterators::TMapIterator<T0, T1> end  (const TMap<T0, T1>& Map) { return Iterators::TMapIterator<T0, T1>(Map, Map.GetAllocationFlags(), Map.NumAllocated()); }

#if defined(_WIN64)
	static_assert(sizeof(TArray<int32>) == 0x10, "TArray has a wrong size!");
	static_assert(sizeof(TSet<int32>) == 0x50, "TSet has a wrong size!");
	static_assert(sizeof(TMap<int32, int32>) == 0x50, "TMap has a wrong size!");
#elif defined(_WIN32)
	static_assert(sizeof(TArray<int32>) == 0x0C, "TArray has a wrong size!");
	static_assert(sizeof(TSet<int32>) == 0x3C, "TSet has a wrong size!");
	static_assert(sizeof(TMap<int32, int32>) == 0x3C, "TMap has a wrong size!");
#endif

#ifndef IMPORT_CPP_SDK_INTO_IDA
}
#endif // IMPORT_CPP_SDK_INTO_IDA
)";

	WriteFileEnd(UEContainersHeader, EFileType::UnrealContainers);
}

/* See https://github.com/Fischsalat/UTF-N */
void CppGenerator::GenerateUnicodeLib(StreamType& UnicodeLib)
{
	WriteFileHead(UnicodeLib, nullptr, EFileType::UnicodeLib, "A simple C++ lib for converting between Utf8, Utf16 and Utf32. See https://github.com/Fischsalat/UTF-N");

	UnicodeLib << R"(
// Lower warning-level and turn off certain warnings for STL compilation
#if (defined(_MSC_VER))
#pragma warning (push, 2) // Push warnings and set warn-level to 2
#pragma warning(disable : 4365) // signed/unsigned mismatch
#pragma warning(disable : 4710) // 'FunctionName' was not inlined
#pragma warning(disable : 4711) // 'FunctionName' selected for automatic inline expansion
#elif (defined(__CLANG__) || defined(__GNUC__))
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif

#include <string>
#include <limits>
#include <cstdint>
#include <type_traits>

#ifdef _DEBUG
#include <stdexcept>
#endif // _DEBUG


// Restore warnings-levels after STL includes
#if (defined(_MSC_VER))
#pragma warning (pop)
#elif (defined(__CLANG__) || defined(__GNUC__))
#pragma GCC diagnostic pop
#endif // Warnings



#if (defined(_MSC_VER))
#pragma warning (push)
#pragma warning (disable: 4514) // C4514 "unreferenced inline function has been removed"
#pragma warning (disable: 4820) // C4820 "'n' bytes padding added after data member '...'"
#pragma warning(disable : 4127) // C4127 conditional expression is constant
#pragma warning(disable : 5045) // C5045 Compiler will insert Spectre mitigation for memory load if /Qspectre switch specified
#pragma warning(disable : 5246) // C5246 'ArrayVariable' the initialization of a subobject should be wrapped in braces
#elif (defined(__CLANG__) || defined(__GNUC__))
#pragma GCC diagnostic push
#endif // Warnings

#ifdef __cpp_constexpr
#define UTF_CONSTEXPR constexpr
#else
#define UTF_CONSTEXPR
#endif // __cpp_constexpr


#ifdef __cpp_if_constexpr
#define UTF_IF_CONSTEXPR constexpr
#else
#define UTF_IF_CONSTEXPR
#endif // __cpp_if_constexpr


#if (defined(__cpp_constexpr) && __cpp_constexpr >= 201304L)
#define UTF_CONSTEXPR14 constexpr
#else 
#define UTF_CONSTEXPR14
#endif

#if (defined(__cpp_constexpr) && __cpp_constexpr >= 201603L)
#define UTF_CONSTEXPR17 constexpr
#else 
#define UTF_CONSTEXPR17 inline
#endif

#if (defined(__cpp_constexpr) && __cpp_constexpr >= 201907L)
#define UTF_CONSTEXPR20 constexpr
#else 
#define UTF_CONSTEXPR20 inline
#endif

#if (defined(__cpp_constexpr) && __cpp_constexpr >= 202211L)
#define UTF_CONSTEXPR23 constexpr
#else 
#define UTF_CONSTEXPR23 inline
#endif

#if (defined(__cpp_constexpr) && __cpp_constexpr >= 202406L)
#define UTF_CONSTEXPR26 constexpr
#else 
#define UTF_CONSTEXPR26 inline
#endif


#ifdef __cpp_nodiscard
#define UTF_NODISCARD [[nodiscard]]
#else
#define UTF_NODISCARD
#endif


namespace UtfN
{
#if defined(__cpp_char8_t)
	typedef char8_t utf_cp8_t;
	typedef char16_t utf_cp16_t;
	typedef char32_t utf_cp32_t;
#elif defined(__cpp_unicode_characters)
	typedef unsigned char utf_cp8_t;
	typedef char16_t utf_cp16_t;
	typedef char32_t utf_cp32_t;
#else
	typedef unsigned char utf_cp8_t;
	typedef uint16_t utf_cp16_t;
	typedef uint32_t utf_cp32_t;
#endif

	namespace UtfImpl
	{
		namespace Utils
		{
			template<typename value_type, typename flag_type>
			UTF_CONSTEXPR UTF_NODISCARD
				bool IsFlagSet(value_type Value, flag_type Flag) noexcept
			{
				return (Value & Flag) == Flag;
			}

			template<typename value_type, typename flag_type>
			UTF_CONSTEXPR UTF_NODISCARD
				value_type GetWithClearedFlag(value_type Value, flag_type Flag) noexcept
			{
				return static_cast<value_type>(Value & static_cast<flag_type>(~Flag));
			}

			// Does not add/remove cv-qualifiers
			template<typename target_type, typename current_type>
			UTF_CONSTEXPR UTF_NODISCARD
				auto ForceCastIfMissmatch(current_type&& Arg) -> std::enable_if_t<std::is_same<std::decay_t<target_type>, std::decay_t<current_type>>::value, current_type>
			{
				return static_cast<current_type>(Arg);
			}

			// Does not add/remove cv-qualifiers
			template<typename target_type, typename current_type>
			UTF_CONSTEXPR UTF_NODISCARD
				auto ForceCastIfMissmatch(current_type&& Arg) -> std::enable_if_t<!std::is_same<std::decay_t<target_type>, std::decay_t<current_type>>::value, target_type>
			{
				return reinterpret_cast<target_type>(Arg);
			}
		}

		// wchar_t is a utf16 codepoint on windows, utf32 on linux
		UTF_CONSTEXPR bool IsWCharUtf32 = sizeof(wchar_t) == 0x4;

		// Any value greater than this is not a valid Unicode symbol
		UTF_CONSTEXPR utf_cp32_t MaxValidUnicodeChar = 0x10FFFF;

		namespace Utf8
		{
			/*
			* Available bits, and max values, for n-byte utf8 characters
			*
			* 01111111 -> 1 byte  -> 7 bits
			* 11011111 -> 2 bytes -> 5 + 6 bits -> 11 bits
			* 11101111 -> 3 bytes -> 4 + 6 + 6 bits -> 16 bits
			* 11110111 -> 4 bytes -> 3 + 6 + 6 + 6 bits -> 21 bits
			*
			* 10111111 -> follow up byte
			*/
			UTF_CONSTEXPR utf_cp32_t Max1ByteValue = (1 <<  7) - 1; //  7 bits available
			UTF_CONSTEXPR utf_cp32_t Max2ByteValue = (1 << 11) - 1; // 11 bits available
			UTF_CONSTEXPR utf_cp32_t Max3ByteValue = (1 << 16) - 1; // 16 bits available
			UTF_CONSTEXPR utf_cp32_t Max4ByteValue = 0x10FFFF;      // 21 bits available, but not fully used

			// Flags for follow-up bytes of multibyte utf8 character
			UTF_CONSTEXPR utf_cp8_t FollowupByteMask = 0b1000'0000;
			UTF_CONSTEXPR utf_cp8_t FollowupByteDataMask = 0b0011'1111;
			UTF_CONSTEXPR utf_cp8_t NumDataBitsInFollowupByte = 0x6;

			// Flags for start-bytes of multibyte utf8 characters
			UTF_CONSTEXPR utf_cp8_t TwoByteFlag = 0b1100'0000;
			UTF_CONSTEXPR utf_cp8_t ThreeByteFlag = 0b1110'0000;
			UTF_CONSTEXPR utf_cp8_t FourByteFlag = 0b1111'0000;

			UTF_CONSTEXPR UTF_NODISCARD
				bool IsValidFollowupCodepoint(const utf_cp8_t Codepoint) noexcept
			{
				// Test the upper 2 bytes for the FollowupByteMask
				return (Codepoint & 0b1100'0000) == FollowupByteMask;
			}

			template<int ByteSize>
			UTF_CONSTEXPR UTF_NODISCARD
				bool IsValidUtf8Sequence(const utf_cp8_t FirstCp, const utf_cp8_t SecondCp, const utf_cp8_t ThirdCp, const utf_cp8_t FourthCp) noexcept
			{
				switch (ByteSize)
				{
				case 1:
				{
					return SecondCp == 0 && ThirdCp == 0 && FourthCp == 0;
				}
				case 4:
				{
					const bool bIsOverlongEncoding = Utils::GetWithClearedFlag(FirstCp, ~Utf8::TwoByteFlag) != 0 && SecondCp == Utf8::FollowupByteMask;
					return !bIsOverlongEncoding && IsValidFollowupCodepoint(SecondCp) && IsValidFollowupCodepoint(ThirdCp) && IsValidFollowupCodepoint(FourthCp);
				}
				case 3:
				{
					const bool bIsOverlongEncoding = Utils::GetWithClearedFlag(FirstCp, ~Utf8::ThreeByteFlag) != 0 && SecondCp == Utf8::FollowupByteMask;
					return !bIsOverlongEncoding && IsValidFollowupCodepoint(SecondCp) && IsValidFollowupCodepoint(ThirdCp) && FourthCp == 0;
				}
				case 2:
				{
					const bool bIsOverlongEncoding = Utils::GetWithClearedFlag(FirstCp, ~Utf8::FourByteFlag) != 0 && SecondCp == Utf8::FollowupByteMask;
					return !bIsOverlongEncoding && IsValidFollowupCodepoint(SecondCp) && ThirdCp == 0 && FourthCp == 0;
				}
				default:
				{
					return false;
					break;
				}
				}
			}
		}

		namespace Utf16
		{
			// Surrogate masks and offset for multibyte utf16 characters
			UTF_CONSTEXPR utf_cp16_t HighSurrogateRangeStart = 0xD800;
			UTF_CONSTEXPR utf_cp16_t LowerSurrogateRangeStart = 0xDC00;

			UTF_CONSTEXPR utf_cp32_t SurrogatePairOffset = 0x10000;

			// Unicode range for 2byte utf16 values
			UTF_CONSTEXPR utf_cp32_t SurrogateRangeLowerBounds = 0xD800;
			UTF_CONSTEXPR utf_cp32_t SurrogateRangeUpperBounds = 0xDFFF;


			UTF_CONSTEXPR UTF_NODISCARD
				bool IsHighSurrogate(const utf_cp16_t Codepoint) noexcept
			{
				// Range [0xD800 - 0xDC00[
				return Codepoint >= HighSurrogateRangeStart && Codepoint < LowerSurrogateRangeStart;
			}
			UTF_CONSTEXPR UTF_NODISCARD
				bool IsLowSurrogate(const utf_cp16_t Codepoint) noexcept
			{
				// Range [0xDC00 - 0xDFFF]
				return Codepoint >= LowerSurrogateRangeStart && Codepoint <= SurrogateRangeUpperBounds;
			}

			// Tests if a utf16 value is a valid Unicode character
			UTF_CONSTEXPR UTF_NODISCARD
				bool IsValidUnicodeChar(const utf_cp16_t LowerCodepoint, const utf_cp16_t UpperCodepoint) noexcept
			{
				const bool IsValidHighSurrogate = IsHighSurrogate(UpperCodepoint);
				const bool IsValidLowSurrogate = IsLowSurrogate(LowerCodepoint);

				// Both needt to be valid
				if (IsValidHighSurrogate)
					return IsValidLowSurrogate;

				// Neither are valid && the codepoints are not in the wrong surrogate ranges
				return !IsValidLowSurrogate && !IsHighSurrogate(LowerCodepoint) && !IsLowSurrogate(UpperCodepoint);
			}
		}

		namespace Utf32
		{
			// Tests if a utf32 value is a valid Unicode character
			UTF_CONSTEXPR UTF_NODISCARD
				bool IsValidUnicodeChar(const utf_cp32_t Codepoint) noexcept
			{
				// Codepoints must be within the valid unicode range and must not be within the range of Surrogate-values
				return Codepoint < MaxValidUnicodeChar && (Codepoint < Utf16::SurrogateRangeLowerBounds || Codepoint > Utf16::SurrogateRangeUpperBounds);
			}
		}

		namespace Iterator
		{
			template<typename child_type>
			class utf_char_iterator_base_child_acessor
			{
			private:
				template<class child_iterator_type, typename codepoint_iterator_type, typename utf_char_type>
				friend class utf_char_iterator_base;

			private:
				static UTF_CONSTEXPR
					void ReadChar(child_type* This)
				{
					return This->ReadChar();
				}
			};

			template<class child_iterator_type, typename codepoint_iterator_type, typename utf_char_type>
			class utf_char_iterator_base
			{
			public:
				UTF_CONSTEXPR utf_char_iterator_base(codepoint_iterator_type Begin, codepoint_iterator_type End)
					: CurrentIterator(Begin), NextCharStartIterator(Begin), EndIterator(End)
				{
					utf_char_iterator_base_child_acessor<child_iterator_type>::ReadChar(static_cast<child_iterator_type*>(this));
				}

				template<typename container_type,
					typename = decltype(std::begin(std::declval<container_type>())), // Has begin
					typename = decltype(std::end(std::declval<container_type>())),   // Has end
					typename iterator_deref_type = decltype(*std::end(std::declval<container_type>())), // Iterator can be dereferenced
					typename = typename std::enable_if<sizeof(typename std::decay<iterator_deref_type>::type) == utf_char_type::GetCodepointSize()>::type // Return-value of derferenced iterator has the same size as one codepoint
				>
				explicit UTF_CONSTEXPR utf_char_iterator_base(container_type& Container)
					: CurrentIterator(std::begin(Container)), NextCharStartIterator(std::begin(Container)), EndIterator(std::end(Container))
				{
					utf_char_iterator_base_child_acessor<child_iterator_type>::ReadChar(static_cast<child_iterator_type*>(this));
				}

			public:
				UTF_CONSTEXPR inline
					child_iterator_type& operator++()
				{
					// Skip ahead to the next char
					CurrentIterator = NextCharStartIterator;

					// Populate the current char and advance the NextCharStartIterator
					utf_char_iterator_base_child_acessor<child_iterator_type>::ReadChar(static_cast<child_iterator_type*>(this));


					return *static_cast<child_iterator_type*>(this);
				}

			public:
				UTF_CONSTEXPR inline
					utf_char_type operator*() const
				{
					return CurrentChar;
				}

				UTF_CONSTEXPR inline bool operator==(const child_iterator_type& Other) const
				{
					return CurrentIterator == Other.CurrentIterator;
				}
				UTF_CONSTEXPR inline
					bool operator!=(const child_iterator_type& Other) const
				{
					return CurrentIterator != Other.CurrentIterator;
				}

				UTF_CONSTEXPR inline
					explicit operator bool() const
				{
					return this->CurrentIterator != this->EndIterator;
				}

			public:
				UTF_CONSTEXPR inline 
					child_iterator_type begin()
				{
					return *static_cast<child_iterator_type*>(this);
				}

				UTF_CONSTEXPR inline
					child_iterator_type end()
				{
					return child_iterator_type(EndIterator, EndIterator);
				}

			protected:
				codepoint_iterator_type CurrentIterator; // Current byte pos
				codepoint_iterator_type NextCharStartIterator; // Byte pos of the next character
				codepoint_iterator_type EndIterator; // End Iterator

				utf_char_type CurrentChar; // Current character bytes
			};
		}
	}

	struct utf8_bytes
	{
		utf_cp8_t Codepoints[4] = { 0 };
	};

	struct utf16_pair
	{
		utf_cp16_t Lower = 0;
		utf_cp16_t Upper = 0;
	};

	UTF_CONSTEXPR inline
		bool operator==(const utf8_bytes Left, const utf8_bytes Right) noexcept
	{
		return Left.Codepoints[0] == Right.Codepoints[0]
			&& Left.Codepoints[1] == Right.Codepoints[1]
			&& Left.Codepoints[2] == Right.Codepoints[2]
			&& Left.Codepoints[3] == Right.Codepoints[3];
	}
	UTF_CONSTEXPR inline
		bool operator!=(const utf8_bytes Left, const utf8_bytes Right) noexcept
	{
		return !(Left == Right);
	}

	UTF_CONSTEXPR inline
		bool operator==(const utf16_pair Left, const utf16_pair Right) noexcept
	{
		return Left.Upper == Right.Upper && Left.Lower == Right.Lower;
	}
	UTF_CONSTEXPR inline
		bool operator!=(const utf16_pair Left, const utf16_pair Right) noexcept
	{
		return !(Left == Right);
	}


	enum class UtfEncodingType
	{
		Invalid,
		Utf8,
		Utf16,
		Utf32
	};

	template<UtfEncodingType Encoding>
	struct utf_char;

	typedef utf_char<UtfEncodingType::Utf8> utf_char8;
	typedef utf_char<UtfEncodingType::Utf16> utf_char16;
	typedef utf_char<UtfEncodingType::Utf32> utf_char32;

	template<>
	struct utf_char<UtfEncodingType::Utf8>
	{
		utf8_bytes Char = { 0 };

	public:
		UTF_CONSTEXPR utf_char() = default;
		UTF_CONSTEXPR utf_char(utf_char&&) = default;
		UTF_CONSTEXPR utf_char(const utf_char&) = default;

		UTF_CONSTEXPR utf_char(utf8_bytes InChar) noexcept;

		template<typename char_type, typename = decltype(ParseUtf8CharFromStr(std::declval<const char_type*>()))>
		UTF_CONSTEXPR utf_char(const char_type* SingleCharString) noexcept;

	public:
		UTF_CONSTEXPR utf_char& operator=(utf_char&&) = default;
		UTF_CONSTEXPR utf_char& operator=(const utf_char&) = default;

		UTF_CONSTEXPR utf_char& operator=(utf8_bytes inBytse) noexcept;

	public:
		UTF_CONSTEXPR UTF_NODISCARD       utf_cp8_t&  operator[](const uint8_t Index);
		UTF_CONSTEXPR UTF_NODISCARD const utf_cp8_t&  operator[](const uint8_t Index) const;

		UTF_CONSTEXPR UTF_NODISCARD bool operator==(utf_char8 Other) const noexcept;
		UTF_CONSTEXPR UTF_NODISCARD bool operator!=(utf_char8 Other) const noexcept;

	public:
		UTF_CONSTEXPR UTF_NODISCARD utf_char8 GetAsUtf8() const noexcept;
		UTF_CONSTEXPR UTF_NODISCARD utf_char16 GetAsUtf16() const noexcept;
		UTF_CONSTEXPR UTF_NODISCARD utf_char32 GetAsUtf32() const noexcept;

		UTF_CONSTEXPR UTF_NODISCARD utf8_bytes Get() const;

		UTF_CONSTEXPR UTF_NODISCARD UtfEncodingType GetEncoding() const noexcept;
		UTF_CONSTEXPR UTF_NODISCARD uint8_t GetNumCodepoints() const noexcept;

		UTF_CONSTEXPR UTF_NODISCARD static uint8_t GetCodepointSize() noexcept;
	};

	template<>
	struct utf_char<UtfEncodingType::Utf16>
	{
		utf16_pair Char = { 0 };

	public:
		UTF_CONSTEXPR utf_char() = default;
		UTF_CONSTEXPR utf_char(utf_char&&) = default;
		UTF_CONSTEXPR utf_char(const utf_char&) = default;

		UTF_CONSTEXPR utf_char(utf16_pair InChar) noexcept;

		template<typename char_type, typename = decltype(ParseUtf16CharFromStr(std::declval<const char_type*>()))>
		UTF_CONSTEXPR utf_char(const char_type* SingleCharString) noexcept;

	public:
		UTF_CONSTEXPR utf_char& operator=(utf_char&&) = default;
		UTF_CONSTEXPR utf_char& operator=(const utf_char&) = default;

		UTF_CONSTEXPR utf_char& operator=(utf16_pair inBytse) noexcept;

	public:
		UTF_CONSTEXPR UTF_NODISCARD bool operator==(utf_char16 Other) const noexcept;
		UTF_CONSTEXPR UTF_NODISCARD bool operator!=(utf_char16 Other) const noexcept;

	public:
		UTF_CONSTEXPR UTF_NODISCARD utf_char8 GetAsUtf8() const noexcept;
		UTF_CONSTEXPR UTF_NODISCARD utf_char16 GetAsUtf16() const noexcept;
		UTF_CONSTEXPR UTF_NODISCARD utf_char32 GetAsUtf32() const noexcept;

		UTF_CONSTEXPR UTF_NODISCARD utf16_pair Get() const noexcept;

		UTF_CONSTEXPR UTF_NODISCARD UtfEncodingType GetEncoding() const noexcept;
		UTF_CONSTEXPR UTF_NODISCARD uint8_t GetNumCodepoints() const noexcept;

		UTF_CONSTEXPR UTF_NODISCARD static uint8_t GetCodepointSize() noexcept;
	};
)";

	UnicodeLib << R"(
	template<>
	struct utf_char<UtfEncodingType::Utf32>
	{
		utf_cp32_t Char = { 0 };

	public:
		UTF_CONSTEXPR utf_char() = default;
		UTF_CONSTEXPR utf_char(utf_char&&) = default;
		UTF_CONSTEXPR utf_char(const utf_char&) = default;

		UTF_CONSTEXPR utf_char(utf_cp32_t InChar) noexcept;

		template<typename char_type, typename = decltype(ParseUtf32CharFromStr(std::declval<const char_type*>()))>
		UTF_CONSTEXPR utf_char(const char_type* SingleCharString) noexcept;

	public:
		UTF_CONSTEXPR utf_char& operator=(utf_char&&) = default;
		UTF_CONSTEXPR utf_char& operator=(const utf_char&) = default;

		UTF_CONSTEXPR utf_char& operator=(utf_cp32_t inBytse) noexcept;

	public:
		UTF_CONSTEXPR UTF_NODISCARD bool operator==(utf_char32 Other) const noexcept;
		UTF_CONSTEXPR UTF_NODISCARD bool operator!=(utf_char32 Other) const noexcept;

	public:
		UTF_CONSTEXPR UTF_NODISCARD utf_char8 GetAsUtf8() const noexcept;
		UTF_CONSTEXPR UTF_NODISCARD utf_char16 GetAsUtf16() const noexcept;
		UTF_CONSTEXPR UTF_NODISCARD utf_char32 GetAsUtf32() const noexcept;

		UTF_CONSTEXPR UTF_NODISCARD utf_cp32_t Get() const noexcept;

		UTF_CONSTEXPR UTF_NODISCARD UtfEncodingType GetEncoding() const noexcept;
		UTF_CONSTEXPR UTF_NODISCARD uint8_t GetNumCodepoints() const noexcept;

		UTF_CONSTEXPR UTF_NODISCARD static uint8_t GetCodepointSize() noexcept;
	};

	UTF_CONSTEXPR UTF_NODISCARD
		uint8_t GetUtf8CharLenght(const utf_cp8_t C) noexcept
	{
		using namespace UtfImpl;

		/* No flag for any other byte-count is set */
		if ((C & 0b1000'0000) == 0)
		{
			return 0x1;
		}
		else if (Utils::IsFlagSet(C, Utf8::FourByteFlag))
		{
			return 0x4;
		}
		else if (Utils::IsFlagSet(C, Utf8::ThreeByteFlag))
		{
			return 0x3;
		}
		else if (Utils::IsFlagSet(C, Utf8::TwoByteFlag))
		{
			return 0x2;
		}
		else
		{
			/* Invalid! This is a follow up codepoint but conversion needs to start at the start-codepoint. */
			return 0x0;
		}
	}

	UTF_CONSTEXPR UTF_NODISCARD
		uint8_t GetUtf16CharLenght(const utf_cp16_t UpperCodepoint) noexcept
	{
		if (UtfImpl::Utf16::IsHighSurrogate(UpperCodepoint))
			return 0x2;

		return 0x1;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		utf_char16 Utf32ToUtf16Pair(const utf_char32 Character) noexcept
	{
		using namespace UtfImpl;

		if (!Utf32::IsValidUnicodeChar(Character.Char))
			return utf16_pair{};

		utf16_pair RetCharPair;

		if (Character.Char > USHRT_MAX)
		{
			const utf_cp32_t PreparedCodepoint = Character.Char - Utf16::SurrogatePairOffset;

			RetCharPair.Upper = (PreparedCodepoint >> 10) & 0b1111111111;
			RetCharPair.Lower = PreparedCodepoint & 0b1111111111;

			// Surrogate-pair starting ranges for higher/lower surrogates
			RetCharPair.Upper += Utf16::HighSurrogateRangeStart;
			RetCharPair.Lower += Utf16::LowerSurrogateRangeStart;

			return RetCharPair;
		}

		RetCharPair.Lower = static_cast<utf_cp16_t>(Character.Char);

		return RetCharPair;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		utf_char32 Utf16PairToUtf32(const utf_char16 Character) noexcept
	{
		using namespace UtfImpl;

		// The surrogate-values are not valid Unicode codepoints
		if (!Utf16::IsValidUnicodeChar(Character.Char.Lower, Character.Char.Upper))
			return utf_cp32_t{ 0 };

		if (Character.Char.Upper)
		{
			// Move the characters back from the surrogate range to the normal range
			const utf_cp16_t UpperCodepointWithoutSurrogate = static_cast<utf_cp16_t>(Character.Char.Upper - Utf16::HighSurrogateRangeStart);
			const utf_cp16_t LowerCodepointWithoutSurrogate = static_cast<utf_cp16_t>(Character.Char.Lower - Utf16::LowerSurrogateRangeStart);

			return ((static_cast<utf_cp32_t>(UpperCodepointWithoutSurrogate) << 10) | LowerCodepointWithoutSurrogate) + Utf16::SurrogatePairOffset;
		}

		return Character.Char.Lower;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		utf_char8 Utf32ToUtf8Bytes(const utf_char32 Character) noexcept
	{
		using namespace UtfImpl;
		using namespace UtfImpl::Utf8;

		if (!Utf32::IsValidUnicodeChar(Character.Char))
			return utf_char8{};

		utf8_bytes RetBytes;

		if (Character.Char <= Max1ByteValue)
		{
			RetBytes.Codepoints[0] = static_cast<utf_cp8_t>(Character.Char);
		}
		else if (Character.Char <= Max2ByteValue)
		{
			/* Upper 3 bits of first byte are reserved for byte-lengh. */
			RetBytes.Codepoints[0] = TwoByteFlag;
			RetBytes.Codepoints[0] |= Character.Char >> NumDataBitsInFollowupByte; // Lower bits stored in 2nd byte

			RetBytes.Codepoints[1] |= FollowupByteMask;
			RetBytes.Codepoints[1] |= Character.Char & FollowupByteDataMask;
		}
		else if (Character.Char <= Max3ByteValue)
		{
			/* Upper 4 bits of first byte are reserved for byte-lengh. */
			RetBytes.Codepoints[0] = ThreeByteFlag;
			RetBytes.Codepoints[0] |= Character.Char >> (NumDataBitsInFollowupByte * 2); // Lower bits stored in 2nd and 3rd bytes

			RetBytes.Codepoints[1] = FollowupByteMask;
			RetBytes.Codepoints[1] |= (Character.Char >> NumDataBitsInFollowupByte) & FollowupByteDataMask; // Lower bits stored in 2nd byte

			RetBytes.Codepoints[2] = FollowupByteMask;
			RetBytes.Codepoints[2] |= Character.Char & FollowupByteDataMask;
		}
		else if (Character.Char <= Max4ByteValue)
		{
			/* Upper 5 bits of first byte are reserved for byte-lengh. */
			RetBytes.Codepoints[0] = FourByteFlag;
			RetBytes.Codepoints[0] |= Character.Char >> (NumDataBitsInFollowupByte * 3); // Lower bits stored in 2nd, 3rd and 4th bytes

			RetBytes.Codepoints[1] = FollowupByteMask;
			RetBytes.Codepoints[1] |= (Character.Char >> (NumDataBitsInFollowupByte * 2)) & FollowupByteDataMask; // Lower bits stored in 3rd and 4th bytes

			RetBytes.Codepoints[2] = FollowupByteMask;
			RetBytes.Codepoints[2] |= (Character.Char >> NumDataBitsInFollowupByte) & FollowupByteDataMask; // Lower bits stored in 4th byte

			RetBytes.Codepoints[3] = FollowupByteMask;
			RetBytes.Codepoints[3] |= Character.Char & FollowupByteDataMask;
		}
		else
		{
			/* Above max allowed value. Invalid codepoint. */
			return RetBytes;
		}

		return RetBytes;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		utf_cp32_t Utf8BytesToUtf32(const utf_char8 Character) noexcept
	{
		using namespace UtfImpl;
		using namespace UtfImpl::Utf8;

		/* No flag for any other byte-count is set */
		if ((Character[0] & 0b1000'0000) == 0)
		{
			if (!Utf8::IsValidUtf8Sequence<1>(Character[0], Character[1], Character[2], Character[3])) // Verifies encoding
				return utf_cp32_t{ 0 };

			return Character[0];
		}
		else if (Utils::IsFlagSet(Character[0], FourByteFlag))
		{
			utf_cp32_t RetChar = Utils::GetWithClearedFlag(Character[3], FollowupByteMask);
			RetChar |= Utils::GetWithClearedFlag(Character[2], FollowupByteMask) << (NumDataBitsInFollowupByte * 1); // Clear the FollowupByteMask and move the bits to the right position
			RetChar |= Utils::GetWithClearedFlag(Character[1], FollowupByteMask) << (NumDataBitsInFollowupByte * 2); // Clear the FollowupByteMask and move the bits to the right position
			RetChar |= Utils::GetWithClearedFlag(Character[0], FourByteFlag) << (NumDataBitsInFollowupByte * 3); // Clear the FourByteFlag and move the bits to the right position

			if (!Utf8::IsValidUtf8Sequence<4>(Character[0], Character[1], Character[2], Character[3])  // Verifies encoding
				|| !Utf32::IsValidUnicodeChar(RetChar)) // Verifies ranges
				return utf_cp32_t{ 0 };

			return RetChar;
		}
		else if (Utils::IsFlagSet(Character[0], ThreeByteFlag))
		{
			utf_cp32_t RetChar = Utils::GetWithClearedFlag(Character[2], FollowupByteMask);
			RetChar |= Utils::GetWithClearedFlag(Character[1], FollowupByteMask) << (NumDataBitsInFollowupByte * 1); // Clear the FollowupByteMask and move the bits to the right position
			RetChar |= Utils::GetWithClearedFlag(Character[0], ThreeByteFlag) << (NumDataBitsInFollowupByte * 2); // Clear the ThreeByteFlag and move the bits to the right position

			if (!Utf8::IsValidUtf8Sequence<3>(Character[0], Character[1], Character[2], Character[3]) // Verifies encoding
				|| !Utf32::IsValidUnicodeChar(RetChar)) // Verifies ranges
				return utf_cp32_t{ 0 };

			return RetChar;
		}
		else if (Utils::IsFlagSet(Character[0], TwoByteFlag))
		{
			utf_cp32_t RetChar = Utils::GetWithClearedFlag(Character[1], FollowupByteMask); // Clear the FollowupByteMask and move the bits to the right position
			RetChar |= Utils::GetWithClearedFlag(Character[0], TwoByteFlag) << NumDataBitsInFollowupByte; // Clear the TwoByteFlag and move the bits to the right position

			if (!Utf8::IsValidUtf8Sequence<2>(Character[0], Character[1], Character[2], Character[3]) // Verifies encoding
				|| !Utf32::IsValidUnicodeChar(RetChar)) // Verifies ranges
				return utf_cp32_t{ 0 };

			return RetChar;
		}
		else
		{
			/* Invalid! This is a follow up codepoint but conversion needs to start at the start-codepoint. */
			return 0;
		}
	}

	UTF_CONSTEXPR UTF_NODISCARD
		utf_char8 Utf16PairToUtf8Bytes(const utf_char16 Character) noexcept
	{
		return Utf32ToUtf8Bytes(Utf16PairToUtf32(Character));
	}

	UTF_CONSTEXPR UTF_NODISCARD
		utf_char16 Utf8BytesToUtf16(const utf_char8 Character) noexcept
	{
		return Utf32ToUtf16Pair(Utf8BytesToUtf32(Character));
	}

	template<
		typename codepoint_iterator_type,
		typename iterator_deref_type = decltype(*std::declval<codepoint_iterator_type>()), // Iterator can be dereferenced
		typename = typename std::enable_if<sizeof(typename std::decay<iterator_deref_type>::type) == utf_char8::GetCodepointSize()>::type // Return-value of derferenced iterator has the same size as one codepoint
	>
	class utf8_iterator : public UtfImpl::Iterator::utf_char_iterator_base<utf8_iterator<codepoint_iterator_type>, codepoint_iterator_type, utf_char8>
	{
	private:
		typedef utf8_iterator<codepoint_iterator_type> own_type;

		friend UtfImpl::Iterator::utf_char_iterator_base_child_acessor<own_type>;

	public:
		using UtfImpl::Iterator::utf_char_iterator_base<own_type, codepoint_iterator_type, utf_char8>::utf_char_iterator_base;

	public:
		utf8_iterator() = delete;

	private:
		void ReadChar()
		{
			if (this->NextCharStartIterator == this->EndIterator)
				return;

			// Reset the bytes of the character
			this->CurrentChar = utf8_bytes{ 0 };

			const int CharCodepointCount = GetUtf8CharLenght(static_cast<utf_cp8_t>(*this->NextCharStartIterator));

			for (int i = 0; i < CharCodepointCount; i++)
			{
				// The least character ended abruptly
				if (this->NextCharStartIterator == this->EndIterator)
				{
					this->CurrentIterator = this->EndIterator;
					this->CurrentChar = utf8_bytes{ 0 };
					break;
				}

				this->CurrentChar[static_cast<uint8_t>(i)] = static_cast<utf_cp8_t>(*this->NextCharStartIterator);
				this->NextCharStartIterator++;
			}
		}
	};

	template<
		typename codepoint_iterator_type,
		typename iterator_deref_type = decltype(*std::declval<codepoint_iterator_type>()), // Iterator can be dereferenced
		typename = typename std::enable_if<sizeof(typename std::decay<iterator_deref_type>::type) == utf_char16::GetCodepointSize()>::type // Return-value of derferenced iterator has the same size as one codepoint
	>
	class utf16_iterator : public UtfImpl::Iterator::utf_char_iterator_base<utf16_iterator<codepoint_iterator_type>, codepoint_iterator_type, utf_char16>
	{
	private:
		typedef utf16_iterator<codepoint_iterator_type> own_type;

		friend UtfImpl::Iterator::utf_char_iterator_base_child_acessor<own_type>;

	public:
		using UtfImpl::Iterator::utf_char_iterator_base<own_type, codepoint_iterator_type, utf_char16>::utf_char_iterator_base;

	public:
		utf16_iterator() = delete;

	private:
		UTF_CONSTEXPR void ReadChar()
		{
			if (this->NextCharStartIterator == this->EndIterator)
				return;

			// Reset the bytes of the character
			this->CurrentChar = utf16_pair{ 0 };

			const int CharCodepointCount = GetUtf16CharLenght(static_cast<utf_cp16_t>(*this->NextCharStartIterator));
			
			if (CharCodepointCount == 0x1)
			{
				// Read the only codepoint
				this->CurrentChar.Char.Lower = *this->NextCharStartIterator;
				this->NextCharStartIterator++;

				return;
			}

			// Read the first of two codepoints
			this->CurrentChar.Char.Upper = *this->NextCharStartIterator;
			this->NextCharStartIterator++;

			// The least character ended abruptly
			if (this->NextCharStartIterator == this->EndIterator)
			{
				this->CurrentChar = utf16_pair{ 0 };
				this->CurrentIterator = this->EndIterator;
				return;
			}

			// Read the second of two codepoints
			this->CurrentChar.Char.Lower = *this->NextCharStartIterator;
			this->NextCharStartIterator++;
		}
	};

	template<
		typename codepoint_iterator_type,
		typename iterator_deref_type = decltype(*std::declval<codepoint_iterator_type>()), // Iterator can be dereferenced
		typename = typename std::enable_if<sizeof(typename std::decay<iterator_deref_type>::type) == utf_char32::GetCodepointSize()>::type // Return-value of derferenced iterator has the same size as one codepoint
	>
	class utf32_iterator : public UtfImpl::Iterator::utf_char_iterator_base<utf32_iterator<codepoint_iterator_type>, codepoint_iterator_type, utf_char32>
	{
	private:
		typedef utf32_iterator<codepoint_iterator_type> own_type;

		friend UtfImpl::Iterator::utf_char_iterator_base_child_acessor<own_type>;

	public:
		using UtfImpl::Iterator::utf_char_iterator_base<own_type, codepoint_iterator_type, utf_char32>::utf_char_iterator_base;

	public:
		utf32_iterator() = delete;

	public:
		template<typename char_type = utf_cp32_t>
		auto Replace(const char_type NewChar) -> std::enable_if_t<std::is_assignable<iterator_deref_type, char_type>::value>
		{
			this->CurrentChar = NewChar;
			*this->CurrentIterator = NewChar;
		}

	private:
		void ReadChar()
		{
			if (this->NextCharStartIterator == this->EndIterator)
				return;

			this->CurrentChar = *this->NextCharStartIterator;
			this->NextCharStartIterator++;
		}
	};

	template<typename codepoint_type,
		typename std::enable_if<sizeof(codepoint_type) == 0x1 && std::is_integral<codepoint_type>::value, int>::type = 0
	>
	UTF_CONSTEXPR UTF_NODISCARD
		utf_char8 ParseUtf8CharFromStr(const codepoint_type* Str)
	{
		if (!Str)
			return utf8_bytes{};

		const utf_cp8_t FirstCodepoint = static_cast<utf_cp8_t>(Str[0]);
		const auto CharLength = GetUtf8CharLenght(FirstCodepoint);

		if (CharLength == 0)
			return utf8_bytes{};

		utf8_bytes RetChar;
		RetChar.Codepoints[0] = FirstCodepoint;

		for (int i = 1; i < CharLength; i++)
		{
			const utf_cp8_t CurrentCodepoint = static_cast<utf_cp8_t>(Str[i]);

			// Filters the null-terminator and other invalid followup bytes
			if (!UtfImpl::Utf8::IsValidFollowupCodepoint(CurrentCodepoint))
				return utf8_bytes{};

			RetChar.Codepoints[i] = CurrentCodepoint;
		}

		return RetChar;
	}

	template<typename codepoint_type,
		typename std::enable_if<sizeof(codepoint_type) == 0x2 && std::is_integral<codepoint_type>::value, int>::type = 0
	>
	UTF_CONSTEXPR UTF_NODISCARD
		utf_char16 ParseUtf16CharFromStr(const codepoint_type* Str)
	{
		if (!Str)
			return utf_char16{};

		const utf_cp16_t FirstCodepoint = static_cast<utf_cp16_t>(Str[0]);

		if (GetUtf16CharLenght(FirstCodepoint) == 1)
			return utf16_pair{ FirstCodepoint };

		return utf16_pair{ FirstCodepoint,  static_cast<utf_cp16_t>(Str[1]) };
	}

	template<typename codepoint_type,
		typename std::enable_if<sizeof(codepoint_type) == 0x4 && std::is_integral<codepoint_type>::value, int>::type = 0
	>
	UTF_CONSTEXPR UTF_NODISCARD
		utf_char32 ParseUtf32CharFromStr(const codepoint_type* Str)
	{
		if (!Str)
			return utf_char32{};

		return static_cast<utf_cp32_t>(Str[0]);
	}

)";

	UnicodeLib << R"(
	/*
	 * Conversions from UTF-16 to UTF-8
	 */
	template<typename utf8_char_string,
		typename inner_iterator,
		typename target_char_type = typename std::decay<decltype(*std::begin(std::declval<utf8_char_string>()))>::type
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf8_char_string Utf16StringToUtf8String(utf16_iterator<inner_iterator> StringIteratorToConvert)
	{
		utf8_char_string RetString;

		for (const utf_char16 Char : StringIteratorToConvert)
		{
			const auto NewChar = Utf16PairToUtf8Bytes(Char);

			for (int i = 0; i < NewChar.GetNumCodepoints(); i++)
				RetString += static_cast<target_char_type>(NewChar[static_cast<uint8_t>(i)]);
		}

		return RetString;
	}

	template<typename utf8_char_string, typename utf16_char_string,
		typename inner_iterator = decltype(std::begin(std::declval<const utf16_char_string>())),
		typename = utf16_iterator<inner_iterator>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf8_char_string Utf16StringToUtf8String(const utf16_char_string& StringToConvert)
	{
		return Utf16StringToUtf8String<utf8_char_string>(utf16_iterator<inner_iterator>(StringToConvert));
	}

	template<typename utf8_char_string, typename utf16_char_type, size_t CStrLenght,
		typename = utf16_iterator<utf16_char_type*>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf8_char_string Utf16StringToUtf8String(utf16_char_type(&StringToConvert)[CStrLenght])
	{
		return Utf16StringToUtf8String<utf8_char_string>(utf16_iterator<const utf16_char_type*>(std::begin(StringToConvert), std::end(StringToConvert)));
	}

	template<typename utf8_char_string, typename utf16_char_type,
		typename = utf16_iterator<utf16_char_type*>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf8_char_string Utf16StringToUtf8String(const utf16_char_type* StringToConvert, int NonNullTermiantedLength)
	{
		return Utf16StringToUtf8String<utf8_char_string>(utf16_iterator<const utf16_char_type*>(StringToConvert, StringToConvert + NonNullTermiantedLength));
	}


	/*
	 * Conversions from UTF-32 to UTF-8
	 */
	template<typename utf8_char_string,
		typename inner_iterator,
		typename target_char_type = typename std::decay<decltype(*std::begin(std::declval<utf8_char_string>()))>::type
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf8_char_string Utf32StringToUtf8String(utf32_iterator<inner_iterator> StringIteratorToConvert)
	{
		utf8_char_string RetString;

		for (const utf_char32 Char : StringIteratorToConvert)
		{
			const auto NewChar = Utf32ToUtf8Bytes(Char);

			for (int i = 0; i < NewChar.GetNumCodepoints(); i++)
				RetString += static_cast<target_char_type>(NewChar[static_cast<uint8_t>(i)]);
		}

		return RetString;
	}

	template<typename utf8_char_string, typename utf32_char_string,
		typename inner_iterator = decltype(std::begin(std::declval<utf32_char_string>())),
		typename = utf32_iterator<inner_iterator>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf8_char_string Utf32StringToUtf8String(const utf32_char_string& StringToConvert)
	{
		return Utf32StringToUtf8String<utf8_char_string>(utf32_iterator<inner_iterator>(StringToConvert));
	}

	template<typename utf8_char_string, typename utf32_char_type, size_t cstr_lenght,
		typename = utf32_iterator<utf32_char_type*>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf8_char_string Utf32StringToUtf8String(utf32_char_type(&StringToConvert)[cstr_lenght])
	{
		return Utf32StringToUtf8String<utf8_char_string>(utf32_iterator<const utf32_char_type*>(std::begin(StringToConvert), std::end(StringToConvert)));
	}

	template<typename utf8_char_string, typename utf32_char_type,
		typename = utf32_iterator<utf32_char_type*>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf8_char_string Utf32StringToUtf8String(const utf32_char_type* StringToConvert, int NonNullTermiantedLength)
	{
		return Utf32StringToUtf8String<utf8_char_string>(utf32_iterator<const utf32_char_type*>(StringToConvert, StringToConvert + NonNullTermiantedLength));
	}


	/*
	 * Conversions from UTF-8 to UTF-16
	 */
	template<typename utf16_char_string,
		typename inner_iterator,
		typename target_char_type = typename std::decay<decltype(*std::begin(std::declval<utf16_char_string>()))>::type
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf16_char_string Utf8StringToUtf16String(utf8_iterator<inner_iterator> StringIteratorToConvert)
	{
		utf16_char_string RetString;

		for (const utf_char8 Char : StringIteratorToConvert)
		{
			const auto NewChar = Utf8BytesToUtf16(Char);

			if (NewChar.GetNumCodepoints() > 1)
				RetString += NewChar.Get().Upper;

			RetString += NewChar.Get().Lower;
		}

		return RetString;
	}

	template<typename utf16_char_string, typename utf8_char_string,
		typename inner_iterator = decltype(std::begin(std::declval<utf8_char_string>())),
		typename = utf8_iterator<inner_iterator>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf16_char_string Utf8StringToUtf16String(const utf8_char_string& StringToConvert)
	{
		return Utf8StringToUtf16String<utf16_char_string>(utf8_iterator<inner_iterator>(StringToConvert));
	}

	template<typename utf16_char_string, typename utf8_char_type, size_t cstr_lenght,
		typename = utf8_iterator<utf8_char_type*>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf16_char_string Utf8StringToUtf16String(utf8_char_type(&StringToConvert)[cstr_lenght])
	{
		return Utf32StringToUtf16String<utf16_char_string>(utf8_iterator<const utf8_char_type*>(std::begin(StringToConvert), std::end(StringToConvert)));
	}

	template<typename utf16_char_string, typename utf8_char_type,
		typename = utf8_iterator<utf8_char_type*>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf16_char_string Utf8StringToUtf16String(const utf8_char_type* StringToConvert, int NonNullTermiantedLength)
	{
		return Utf32StringToUtf16String<utf16_char_string>(utf32_iterator<const utf8_char_type*>(StringToConvert, StringToConvert + NonNullTermiantedLength));
	}


	/*
	 * Conversions from UTF-32 to UTF-16
	 */
	template<typename utf16_char_string,
		typename inner_iterator,
		typename target_char_type = typename std::decay<decltype(*std::begin(std::declval<utf16_char_string>()))>::type
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf16_char_string Utf32StringToUtf16String(utf32_iterator<inner_iterator> StringIteratorToConvert)
	{
		utf16_char_string RetString;

		for (const utf_char32 Char : StringIteratorToConvert)
		{
			const auto NewChar = Utf32ToUtf16Pair(Char);

			if (NewChar.GetNumCodepoints() > 1)
				RetString += NewChar.Get().Upper;

			RetString += NewChar.Get().Lower;
		}

		return RetString;
	}

	template<typename utf16_char_string, typename utf32_char_string,
		typename inner_iterator = decltype(std::begin(std::declval<utf32_char_string>())),
		typename = utf32_iterator<inner_iterator>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf16_char_string Utf32StringToUtf16String(const utf32_char_string& StringToConvert)
	{
		return Utf32StringToUtf16String<utf16_char_string>(utf32_iterator<inner_iterator>(StringToConvert));
	}

	template<typename utf16_char_string, typename utf32_char_type, size_t cstr_lenght,
		typename = utf32_iterator<utf32_char_type*>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf16_char_string Utf32StringToUtf16String(utf32_char_type(&StringToConvert)[cstr_lenght])
	{
		return Utf32StringToUtf16String<utf16_char_string>(utf32_iterator<const utf32_char_type*>(std::begin(StringToConvert), std::end(StringToConvert)));
	}

	template<typename utf16_char_string, typename utf32_char_type,
		typename = utf8_iterator<utf32_char_type*>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf16_char_string Utf32StringToUtf16String(const utf32_char_type* StringToConvert, int NonNullTermiantedLength)
	{
		return Utf32StringToUtf16String<utf16_char_string>(utf32_iterator<const utf32_char_type*>(StringToConvert, StringToConvert + NonNullTermiantedLength));
	}


	/*
	 * Conversions from UTF-8 to UTF-32
	 */
	template<typename utf32_char_string,
		typename inner_iterator,
		typename target_char_type = typename std::decay<decltype(*std::begin(std::declval<utf32_char_string>()))>::type
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf32_char_string Utf8StringToUtf32String(utf8_iterator<inner_iterator> StringIteratorToConvert)
	{
		utf32_char_string RetString;

		for (const utf_char8 Char : StringIteratorToConvert)
		{
			RetString += Utf8BytesToUtf32(Char);
		}

		return RetString;
	}

	template<typename utf32_char_string, typename utf8_char_string,
		typename inner_iterator = decltype(std::begin(std::declval<utf8_char_string>())),
		typename = utf8_iterator<inner_iterator>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf32_char_string Utf8StringToUtf32String(const utf8_char_string& StringToConvert)
	{
		return Utf8StringToUtf32String<utf32_char_string>(utf8_iterator<inner_iterator>(StringToConvert));
	}

	template<typename utf32_char_string, typename utf8_char_type, size_t cstr_lenght,
		typename = utf8_iterator<utf8_char_type*>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf32_char_string Utf8StringToUtf32String(utf8_char_type(&StringToConvert)[cstr_lenght])
	{
		return Utf8StringToUtf32String<utf32_char_string>(utf8_iterator<const utf8_char_type*>(std::begin(StringToConvert), std::end(StringToConvert)));
	}

	template<typename utf32_char_string, typename utf8_char_type, size_t cstr_lenght,
		typename = utf8_iterator<utf8_char_type*>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf32_char_string Utf8StringToUtf32String(const utf8_char_type* StringToConvert, int NonNullTermiantedLength)
	{
		return Utf8StringToUtf32String<utf32_char_string>(utf8_iterator<const utf8_char_type*>(StringToConvert, StringToConvert + NonNullTermiantedLength));
	}


	/*
	 * Conversions from UTF-16 to UTF-32
	 */
	template<typename utf32_char_string,
		typename inner_iterator,
		typename target_char_type = typename std::decay<decltype(*std::begin(std::declval<utf32_char_string>()))>::type
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf32_char_string Utf16StringToUtf32String(utf16_iterator<inner_iterator> StringIteratorToConvert)
	{
		utf32_char_string RetString;

		for (const utf_char16 Char : StringIteratorToConvert)
		{
			RetString += Utf16PairToUtf32(Char).Get();
		}

		return RetString;
	}

	template<typename utf32_char_string, typename utf16_char_string,
		typename inner_iterator = decltype(std::begin(std::declval<const utf16_char_string>())),
		typename = utf16_iterator<inner_iterator>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf32_char_string Utf16StringToUtf32String(const utf16_char_string& StringToConvert)
	{
		return Utf16StringToUtf32String<utf32_char_string>(utf16_iterator<inner_iterator>(StringToConvert));
	}

	template<typename utf32_char_string, typename utf16_char_type, size_t cstr_lenght,
		typename = utf16_iterator<utf16_char_type*>
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		utf32_char_string Utf16StringToUtf32String(utf16_char_type(&StringToConvert)[cstr_lenght])
	{
		return Utf16StringToUtf32String<utf32_char_string>(utf16_iterator<const utf16_char_type*>(std::begin(StringToConvert), std::end(StringToConvert)));
	}

	template<typename utf32_char_string, typename utf16_char_type, size_t cstr_lenght,
		typename = utf16_iterator<utf16_char_type*>
	>
		UTF_CONSTEXPR20 UTF_NODISCARD
		utf32_char_string Utf16StringToUtf32String(const utf16_char_type* StringToConvert, int NonNullTermiantedLength)
	{
		return Utf16StringToUtf32String<utf32_char_string>(utf16_iterator<const utf16_char_type*>(StringToConvert, StringToConvert + NonNullTermiantedLength));
	}


	template<typename wstring_type = std::wstring, typename string_type = std::string,
		typename = decltype(std::begin(std::declval<wstring_type>())), // has 'begin()'
		typename = decltype(std::end(std::declval<wstring_type>()))    // has 'end()'
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		string_type WStringToString(const wstring_type& WideString)
	{
		using char_type = typename std::decay<decltype(*std::begin(std::declval<wstring_type>()))>::type;

		// Workaround to missing 'if constexpr (...)' in Cpp14. Satisfies the requirements of conversion-functions. Safe because the incorrect function is never going to be invoked.
		struct dummy_2byte_str { uint16_t* begin() const { return nullptr; };   uint16_t* end() const { return nullptr; }; };
		struct dummy_4byte_str { uint32_t* begin() const { return nullptr; };   uint32_t* end() const { return nullptr; }; };

		if UTF_IF_CONSTEXPR (sizeof(char_type) == 0x2) // UTF-16
		{
			using type_to_use = typename std::conditional<sizeof(char_type) == 2, wstring_type, dummy_2byte_str>::type;
			return Utf16StringToUtf8String<string_type, type_to_use>(UtfImpl::Utils::ForceCastIfMissmatch<const type_to_use&, const wstring_type&>(WideString));
		}
		else // UTF-32
		{
			using type_to_use = typename std::conditional<sizeof(char_type) == 4, wstring_type, dummy_4byte_str>::type;
			return Utf32StringToUtf8String<string_type, type_to_use>(UtfImpl::Utils::ForceCastIfMissmatch<const type_to_use&, const wstring_type&>(WideString));
		}
	}

	template<typename string_type = std::string, typename wstring_type = std::wstring,
		typename = decltype(std::begin(std::declval<string_type>())), // has 'begin()'
		typename = decltype(std::end(std::declval<string_type>()))    // has 'end()'
	>
	UTF_CONSTEXPR20 UTF_NODISCARD
		wstring_type StringToWString(const string_type& NarrowString)
	{
		using char_type = typename std::decay<decltype(*std::begin(std::declval<wstring_type>()))>::type;

		// Workaround to missing 'if constexpr (...)' in Cpp14. Satisfies the requirements of conversion-functions. Safe because the incorrect function is never going to be invoked.
		struct dummy_2byte_str { uint16_t* begin() const { return nullptr; };   uint16_t* end() const { return nullptr; }; };
		struct dummy_4byte_str { uint32_t* begin() const { return nullptr; };   uint32_t* end() const { return nullptr; }; };

		if UTF_IF_CONSTEXPR(sizeof(char_type) == 0x2) // UTF-16
		{
			using type_to_use = typename std::conditional<sizeof(char_type) == 2, wstring_type, dummy_2byte_str>::type;
			return Utf8StringToUtf16String<type_to_use, string_type>(NarrowString);
		}
		else // UTF-32
		{
			using type_to_use = typename std::conditional<sizeof(char_type) == 4, wstring_type, dummy_4byte_str>::type;
			return Utf8StringToUtf32String<type_to_use, string_type>(NarrowString);
		}
	}

)";

	UnicodeLib << R"(
	template<typename byte_iterator_type>
	UTF_CONSTEXPR byte_iterator_type ReplaceUtf8(byte_iterator_type Begin, byte_iterator_type End, utf_cp8_t CharToReplace, utf_cp8_t ReplacementChar)
	{
		using namespace UtfImpl;

		if (Begin == End)
			return End;

		const auto ToReplaceSize = GetUtf8CharLenght(CharToReplace);
		const auto ReplacementSize = GetUtf8CharLenght(ReplacementChar);

		if (ToReplaceSize == ReplacementSize) // Trivial replacement
		{
			// TODO
		}
		else if (ToReplaceSize < ReplacementSize) // 
		{
			// TODO
		}
		else /* if (ToReplaceSize > ReplacementSize) */ // Replace and move following bytes back
		{
			// TODO
		}
	}

	// utf_char spezialization-implementation for Utf8
	UTF_CONSTEXPR utf_char<UtfEncodingType::Utf8>::utf_char(utf8_bytes InChar) noexcept
		: Char(InChar)
	{
	}

	template<typename char_type, typename>
	UTF_CONSTEXPR utf_char<UtfEncodingType::Utf8>::utf_char(const char_type* SingleCharString) noexcept
		: utf_char<UtfEncodingType::Utf8>(ParseUtf8CharFromStr(SingleCharString))
	{
	}

	UTF_CONSTEXPR utf_char<UtfEncodingType::Utf8>& utf_char<UtfEncodingType::Utf8>::operator=(utf8_bytes inBytse) noexcept
	{
		Char.Codepoints[0] = inBytse.Codepoints[0];
		Char.Codepoints[1] = inBytse.Codepoints[1];
		Char.Codepoints[2] = inBytse.Codepoints[2];
		Char.Codepoints[3] = inBytse.Codepoints[3];

		return *this;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		bool utf_char<UtfEncodingType::Utf8>::operator==(utf_char8 Other) const noexcept
	{
		return Char == Other.Char;
	}

	UTF_CONSTEXPR UTF_NODISCARD 
		utf_cp8_t& utf_char<UtfEncodingType::Utf8>::operator[](const uint8_t Index)
	{
#ifdef _DEBUG
		if (Index >= 0x4)
			throw std::out_of_range("Index was greater than 4!");
#endif // _DEBUG
		return Char.Codepoints[Index];
	}

	UTF_CONSTEXPR UTF_NODISCARD
		const utf_cp8_t& utf_char<UtfEncodingType::Utf8>::operator[](const uint8_t Index) const
	{
#ifdef _DEBUG
		if (Index >= 0x4)
			throw std::out_of_range("Index was greater than 4!");
#endif // _DEBUG
		return Char.Codepoints[Index];
	}

	UTF_CONSTEXPR UTF_NODISCARD
		bool utf_char<UtfEncodingType::Utf8>::operator!=(utf_char8 Other) const noexcept
	{
		return Char != Other.Char;
	}
	
	UTF_CONSTEXPR UTF_NODISCARD
		utf_char8 utf_char<UtfEncodingType::Utf8>::GetAsUtf8() const noexcept
	{
		return *this;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		utf_char16 utf_char<UtfEncodingType::Utf8>::GetAsUtf16() const noexcept
	{
		return Utf8BytesToUtf16(*this);
	}

	UTF_CONSTEXPR UTF_NODISCARD
		utf_char32 utf_char<UtfEncodingType::Utf8>::GetAsUtf32() const noexcept
	{
		return Utf8BytesToUtf32(*this);
	}

	UTF_CONSTEXPR UTF_NODISCARD
		utf8_bytes utf_char<UtfEncodingType::Utf8>::Get() const
	{
		return Char;
	}
	
	UTF_CONSTEXPR UTF_NODISCARD
		UtfEncodingType utf_char<UtfEncodingType::Utf8>::GetEncoding() const noexcept
	{
		return UtfEncodingType::Utf8;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		uint8_t utf_char<UtfEncodingType::Utf8>::GetNumCodepoints() const noexcept
	{
		return GetUtf8CharLenght(Char.Codepoints[0]);
	}

	UTF_CONSTEXPR UTF_NODISCARD
		/* static */ uint8_t utf_char<UtfEncodingType::Utf8>::GetCodepointSize() noexcept
	{
		return 0x1;
	}



	// utf_char spezialization-implementation for Utf8
	UTF_CONSTEXPR utf_char<UtfEncodingType::Utf16>::utf_char(utf16_pair InChar) noexcept
		: Char(InChar)
	{
	}

	template<typename char_type, typename>
	UTF_CONSTEXPR utf_char<UtfEncodingType::Utf16>::utf_char(const char_type* SingleCharString) noexcept
		: utf_char<UtfEncodingType::Utf16>(ParseUtf16CharFromStr(SingleCharString))
	{
	}

	UTF_CONSTEXPR utf_char<UtfEncodingType::Utf16>& utf_char<UtfEncodingType::Utf16>::operator=(utf16_pair inBytse) noexcept
	{
		Char.Upper = inBytse.Upper;
		Char.Lower = inBytse.Lower;

		return *this;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		bool utf_char<UtfEncodingType::Utf16>::operator==(utf_char16 Other) const noexcept
	{
		return Char == Other.Char;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		bool utf_char<UtfEncodingType::Utf16>::operator!=(utf_char16 Other) const noexcept
	{
		return Char != Other.Char;
	}

	UTF_CONSTEXPR UTF_NODISCARD 
		utf_char8 utf_char<UtfEncodingType::Utf16>::GetAsUtf8() const noexcept
	{
		return Utf16PairToUtf8Bytes(Char);
	}

	UTF_CONSTEXPR UTF_NODISCARD 
		utf_char16 utf_char<UtfEncodingType::Utf16>::GetAsUtf16() const noexcept
	{
		return Char;
	}

	UTF_CONSTEXPR UTF_NODISCARD 
		utf_char32 utf_char<UtfEncodingType::Utf16>::GetAsUtf32() const noexcept
	{
		return Utf16PairToUtf32(Char);
	}

	UTF_CONSTEXPR UTF_NODISCARD 
		utf16_pair utf_char<UtfEncodingType::Utf16>::Get() const noexcept
	{
		return Char;
	}

	UTF_CONSTEXPR UTF_NODISCARD 
		UtfEncodingType utf_char<UtfEncodingType::Utf16>::GetEncoding() const noexcept
	{
		return UtfEncodingType::Utf16;
	}

	UTF_CONSTEXPR UTF_NODISCARD 
		uint8_t utf_char<UtfEncodingType::Utf16>::GetNumCodepoints() const noexcept
	{
		return GetUtf16CharLenght(Char.Upper);
	}

	UTF_CONSTEXPR UTF_NODISCARD
		/* static */ uint8_t utf_char<UtfEncodingType::Utf16>::GetCodepointSize() noexcept
	{
		return 0x2;
	}



	// utf_char spezialization-implementation for Utf32
	UTF_CONSTEXPR utf_char<UtfEncodingType::Utf32>::utf_char(utf_cp32_t InChar) noexcept
		: Char(InChar)
	{
	}

	template<typename char_type, typename>
	UTF_CONSTEXPR utf_char<UtfEncodingType::Utf32>::utf_char(const char_type* SingleCharString) noexcept
		: Char(*SingleCharString)
	{
	}

	UTF_CONSTEXPR utf_char<UtfEncodingType::Utf32>& utf_char<UtfEncodingType::Utf32>::operator=(utf_cp32_t inBytse) noexcept
	{
		Char = inBytse;
		return *this;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		bool utf_char<UtfEncodingType::Utf32>::operator==(utf_char32 Other) const noexcept
	{
		return Char == Other.Char;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		bool utf_char<UtfEncodingType::Utf32>::operator!=(utf_char32 Other) const noexcept
	{
		return Char != Other.Char;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		utf_char8 utf_char<UtfEncodingType::Utf32>::GetAsUtf8() const noexcept
	{
		return Utf32ToUtf8Bytes(Char);
	}

	UTF_CONSTEXPR UTF_NODISCARD
		utf_char16 utf_char<UtfEncodingType::Utf32>::GetAsUtf16() const noexcept
	{
		return Utf32ToUtf16Pair(Char);
	}

	UTF_CONSTEXPR UTF_NODISCARD
		utf_char32 utf_char<UtfEncodingType::Utf32>::GetAsUtf32() const noexcept
	{
		return Char;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		utf_cp32_t utf_char<UtfEncodingType::Utf32>::Get() const noexcept
	{
		return Char;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		UtfEncodingType utf_char<UtfEncodingType::Utf32>::GetEncoding() const noexcept
	{
		return UtfEncodingType::Utf32;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		uint8_t utf_char<UtfEncodingType::Utf32>::GetNumCodepoints() const noexcept
	{
		return 0x1;
	}

	UTF_CONSTEXPR UTF_NODISCARD
		/* static */ uint8_t utf_char<UtfEncodingType::Utf32>::GetCodepointSize() noexcept
	{
		return 0x4;
	}
}

#undef UTF_CONSTEXPR
#undef UTF_CONSTEXPR14
#undef UTF_CONSTEXPR17
#undef UTF_CONSTEXPR20
#undef UTF_CONSTEXPR23
#undef UTF_CONSTEXPR26


// Restore all warnings suppressed for the UTF-N implementation
#if (defined(_MSC_VER))
#pragma warning (pop)
#elif (defined(__CLANG__) || defined(__GNUC__))
#pragma GCC diagnostic pop
#endif // Warnings)";

	WriteFileEnd(UnicodeLib, EFileType::UnicodeLib);
}
