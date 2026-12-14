// Copyright 2026 RainButterfly. All Rights Reserved.

#include "K2NodeForGraph.h"
#include "GraphNode.h"
#include "Engine/Engine.h"
#include "Math/RandomStream.h"
#include "BlueprintNodeSpawner.h"
#include "BlueprintActionDatabaseRegistrar.h"
#include "FunctionTools.h"
#include "GraphView.h"
#include "K2Node_CallFunction.h"
#include "K2Node_Self.h"
#include "KismetCompiler.h"
#include "K2Node_MakeStruct.h"
#include "Editor.h"  // 用于GEditor
#include "GUIDClass.h"
#include "EdGraph/EdGraphPin.h"
#include "Kismet/KismetStringLibrary.h"

FString GenerateRandomString(int32 Length)
{
	const FString ValidChars = TEXT("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789");
    
	// 创建随机数生成器
	FRandomStream RandomStream;
	RandomStream.GenerateNewSeed(); // 生成新的随机种子
    
	FString Result;
	Result.Reserve(Length); // 预分配内存提高性能
    
	for (int32 i = 0; i < Length; ++i)
	{
		// 从有效字符中随机选择一个
		int32 RandomIndex = RandomStream.RandHelper(ValidChars.Len());
		Result.AppendChar(ValidChars[RandomIndex]);
	}
	return Result;
}

#if USE

std::suspend_never FEditorLinkerTask::promise_type::initial_suspend() noexcept
{
	return {};
}
std::suspend_never FEditorLinkerTask::promise_type::final_suspend() noexcept
{
	return {};
}
FEditorLinkerTask FEditorLinkerTask::promise_type::get_return_object() noexcept
{
	return {};
}

void FEditorLinkerTask::promise_type::return_void() noexcept {}


void FEditorLinkerTask::promise_type::unhandled_exception() noexcept
{
	UE_LOG(LogTemp, Error, TEXT("Coroutine exception occurred."));
#ifdef GraphWeaverTestCode
	WAITING_MOD_LOG_UK2NODE();
#endif
}


bool FPollAwaiter::IsConditionMet(std::shared_ptr<PollState> State)
{
	UK2Node* Node = State->WeakOwner.Get();
	if (!Node || !IsValid(Node))
		return false;

	UBlueprint* Blueprint = Node->GetBlueprint();
	if (!Blueprint)
	{
		UE_LOG(LogTemp, Warning, TEXT("等待蓝图初始化..."));
		return false;
	}

	TArray<UEdGraph*> AllGraphs;
	Blueprint->GetAllGraphs(AllGraphs);
	for (auto Graph : AllGraphs)
	{
		if (Graph->Nodes.Contains(Node))
			return true;
	}
	
	return false;
}
void FPollAwaiter::StartPolling(std::shared_ptr<PollState> State, float ElapsedTime)
{
	//如果执行完了寻找任务或者还没有在Blueprint->Nodes里面找到目标View，目标View就直接被删除了，此时不需要再执行协程函数了
	if (!State->bIsActive || !State->WeakOwner.IsValid())
		return ;

	//更新剩余时间
	State->ElapsedTime = ElapsedTime;

	//如果在Nodes里找到了目标View或者直接用户电脑运行太慢，超过了最大运行上限时间，就直接恢复协程执行最后一个阶段
	if (IsConditionMet(State) || State->ElapsedTime >= State->TimeoutSeconds)
	{
		State->bIsActive = false;
		AsyncTask(ENamedThreads::GameThread,
			[State]()
			{
				//检查Handle是否还有效，Handle控制的任务是否已经完成
				if (State->Handle && !State->Handle.done())
					State->Handle.resume();
			});
		return ;
	}

	//使用编辑器全局定时器
	if (UWorld* EditorWorld = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr ; EditorWorld)
	{
		FTimerManager& TimerManager = EditorWorld->GetTimerManager();
		//设置定时器
		TimerManager.SetTimer(State->TimerHandle,
			[State, NextElapsedTime = ElapsedTime + 0.1f]() mutable 
			{
				AsyncTask(ENamedThreads::GameThread,
					[State, NextElapsedTime]()
					{
						StartPolling(State, NextElapsedTime);
					});
			},
			0.1f,
			false
			);
	}
}
bool FPollAwaiter::await_ready() noexcept
{
	return TimeoutSeconds <= 0.f;
}
void FPollAwaiter::await_suspend(std::coroutine_handle<> handle) noexcept
{
	// 创建共享状态对象，延续生命周期
	auto SharedState = std::make_shared<PollState>();
	SharedState->Handle = handle;
	SharedState->TimeoutSeconds = TimeoutSeconds;
	SharedState->WeakOwner = WeakOwner;
	SharedState->bIsActive = bIsActive.load();
    	
	StartPolling(SharedState, 0.0f);
}
void FPollAwaiter::await_resume() noexcept
{
}

#endif

FString AllGraphViewArray::GetKeyName(UK2Node_SpawnGraphView* View)
{
	return View->GetGraphViewNamePin()->DefaultValue;
}

void AllGraphViewArray::AddView(UK2Node_SpawnGraphView* View)
{
	if (!IsValid(View))[[unlikely]]  // 安全检查
		return ;
	ViewName.Emplace(GetKeyName(View), View);
}

void AllGraphViewArray::RemoveView(UK2Node_SpawnGraphView* View)
{
	ViewName.Find(GetKeyName(View))->Reset();
}


void UK2Node_SpawnGraphView::ResetRedoUndo()
{
	RedoUndoNewTop = 0;
	RedoUndoOldTop = 0;
}


#define LLOCTEXT_NAMESPACE "GraphViewKN"


UEdGraphPin* UK2Node_SpawnGraphView::GetNamesConfigPin() const
{
	for (auto Pin : Pins)
	{
		if (Pin->PinName.ToString() == PinNameHelper.ConstructConfig && Pin->Direction == EGPD_Input)
			return Pin;
	}
	return nullptr;
}


UEdGraphPin* UK2Node_SpawnGraphView::GetReturnValuePin() const
{
	for (auto Pin: Pins)
	{
		if (Pin->PinName.ToString() == PinNameHelper.ReturnValue && Pin->Direction == EGPD_Output)
			return Pin;
	}
	return nullptr;
}

UEdGraphPin* UK2Node_SpawnGraphView::GetViewLinkNamePin() const
{
	for (auto Pin : Pins)
	{
		if (Pin->PinName.ToString() == PinNameHelper.LinkViewName)
			return Pin;
	}
	return nullptr;
}

UEdGraphPin* UK2Node_SpawnGraphView::GetGraphViewNamePin() const
{
	for (auto Pin : Pins)
	{
		if (Pin->PinName.ToString() == PinNameHelper.GraphViewName)
			return Pin;
	}
	return nullptr;
}

UEdGraphPin* UK2Node_SpawnGraphView::GetDealSameNodePin() const
{
	for (auto Pin : Pins)
	{
		if (Pin->PinName.ToString() == PinNameHelper.WayToDealSameNode)
			return Pin;
	}
	return nullptr;
}

UEdGraphPin* UK2Node_SpawnGraphView::GetNodeInfoTypePin() const
{
	for (auto Pin : Pins)
	{
		if (Pin->PinName.ToString() == PinNameHelper.RealNodesType)
			return Pin;
	}
	return nullptr;
}

UEdGraphPin* UK2Node_SpawnGraphView::GetAllocateSizePin() const
{
	for (auto Pin : Pins)
	{
		if (Pin->PinName.ToString() == PinNameHelper.AllocateSize)
			return Pin;
	}
	return nullptr;
}

void UK2Node_SpawnGraphView::CopyPinValueFromOldView()
{
	OldGraphViewName = GetGraphViewNamePin()->DefaultValue;
	OldViewLinkName = GetViewLinkNamePin()->DefaultValue;
	NodeInfoBase = Cast<UNodeInfoBase_GraphWeaver>(GetNodeInfoTypePin()->DefaultObject);
	OldAllocateSize = UKismetStringLibrary::Conv_StringToInt(GetAllocateSizePin()->DefaultValue);
	auto ConstructConfigPin = GetNamesConfigPin();
	if (ConstructConfigPin->SubPins.Num() > 0)
	{
		for (auto Pin : ConstructConfigPin->SubPins)
		{
			if (Pin->PinName.ToString() == PinNameHelper.ConstructConfig_NamingOfRules)
				ConstructConfigNamingOfRules = Pin->DefaultValue.ToBool();
			if (Pin->PinName.ToString() == PinNameHelper.ConstructConfig_Precision)
				ConstructConfigPrecision = UKismetStringLibrary::Conv_StringToInt(Pin->DefaultValue);
		}
	}
}

void UK2Node_SpawnGraphView::UpdateGraphViewName()
{
	Again:
	FString Name = GenerateRandomString(5);
	if (AllGraphViewArray::Get().GetAllViews().Contains(Name))
		goto Again;
	GetGraphViewNamePin()->DefaultValue = Name;
}

void UK2Node_SpawnGraphView::UpdateLinkNameForThisNode()
{
	FString Name = UserGuid.ToString() + FDateTime::UtcNow().ToString() + "_View";
	GetViewLinkNamePin()->DefaultValue = Name;
}

#if UNUSE

FEditorLinkerTask UK2Node_SpawnGraphView::DelayLinkChild_Link()
{
	double WaitTime = MaxWaitTime;
	if (WaitTime <= 0.2f)
		WaitTime = 0.2f;
	//由于放置View的一瞬间，蓝图的Nodes里面还没有记录该节点，需要等待记录之后再执行
	FPollAwaiter WaitViewJoinInBlueprint(WaitTime, this);
	co_await WaitViewJoinInBlueprint;
	// 延迟结束后，安全执行查找
	FindWaitNodeChildByLink();
	//FindWaitDCChildByLink();
	co_return;
}

#endif

void UK2Node_SpawnGraphView::PreEditUndo()
{
	Super::PreEditUndo();
	RedoUndoOldTop = RedoUndoNewTop;
}

void UK2Node_SpawnGraphView::PostEditUndo()
{
	//这里缺少一个重要逻辑:需要检查对于那种从蓝图里面删除之后又重新生成的节点他们的名字是否和
	//已经存在的产生了冲突.如果冲突,需要额外处理
	Super::PostEditUndo();
	auto Changed =  RedoUndo.Handle();
	if (Changed == false)
		return ;
	
	{
		bool Find = false;
		TArray<UEdGraph*> AllGraph;
		GetBlueprint()->GetAllGraphs(AllGraph);
		for (auto Graph : AllGraph)
		{
			for (auto Node : Graph->Nodes)
			{
				if (UK2Node_SpawnGraphView* SpawnNode = Cast<UK2Node_SpawnGraphView>(Node) ; SpawnNode)
				{
					if (SpawnNode == this)
					{
						Find = true;
						break ;
					}
				}
			}
			if (Find == true)
				break ;
		}
		if (Find == true)
		{
#ifdef GraphWeaverTestCode
			UE_LOG(GraphWeaverLog, Log, TEXT("UK2Node_SpawnGraphView::PostEditUndo: FindView"));
			EMPTY_LOG_UK2NODE()
#endif
			AllGraphViewArray::Get().AddView(this);
			for (auto NodeIt  = AllGraphNodeArray::Get().GetAllNodes().CreateIterator(); NodeIt; ++NodeIt)
			{
				auto Node = NodeIt.Value().Get();
				if (IsValid(Node))
				{
					if (Node->GetGraphViewNamePin()->DefaultValue == GetGraphViewNamePin()->DefaultValue)
					{
						Node->GetViewLinkNamePin()->DefaultValue = GetViewLinkNamePin()->DefaultValue;
						Node->GetBlueprint()->Status = BS_Dirty;
						Node->GetGraph()->NotifyNodeChanged(Node);
					}
				}
			}
			return ;
		}
		//NotFind, 说明节点从蓝图里面被移除了
		AllGraphViewArray::Get().RemoveView(this);
		for (auto NodeIt  = AllGraphNodeArray::Get().GetAllNodes().CreateIterator(); NodeIt; ++NodeIt)
		{
			auto Node = NodeIt.Value().Get();
			if (IsValid(Node))
			{
				if (Node->GetGraphViewNamePin()->DefaultValue == GetGraphViewNamePin()->DefaultValue)
				{
					Node->GetViewLinkNamePin()->DefaultValue.Reset();
					Node->GetBlueprint()->Status = BS_Dirty;
					Node->GetGraph()->NotifyNodeChanged(Node);
				}
			}
		}
#ifdef GraphWeaverTestCode
		UE_LOG(GraphWeaverLog, Error, TEXT("UK2Node_SpawnGraphView::PostEditUndo: NotFindView"))
		EMPTY_LOG_UK2NODE()
#endif
	}
}

void UK2Node_SpawnGraphView::AllocateDefaultPins()
{
	auto K2Schema = GetDefault<UEdGraphSchema_K2>();
	
	CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Exec, UEdGraphSchema_K2::PN_Execute);
	
	CreatePin(EGPD_Output, UEdGraphSchema_K2::PC_Exec, UEdGraphSchema_K2::PN_Then);

	UEdGraphPin* GraphNamePin = CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_String, *PinNameHelper.GraphViewName);
	GraphNamePin->bDefaultValueIsReadOnly = true;

	UEdGraphPin* LinkViewNamePin = CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_String,
	*PinNameHelper.LinkViewName);
	LinkViewNamePin->bDefaultValueIsReadOnly = true;
#ifndef GraphWeaverTestCode
	LinkViewNamePin->bHidden = true;
#endif
	
	UEnum* DealSameNodeEnum = StaticEnum<NAWayToDealSameGraphNode::EWayToDealSameGraphNode>();
	UEdGraphPin* DealSameNodePin = CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Byte, DealSameNodeEnum,
		*PinNameHelper.WayToDealSameNode);
	DealSameNodePin->DefaultValue = DealSameNodeEnum->GetNameStringByIndex(IndexValueOfWayToDealSameNode);

	auto RealNodesType = CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Class,
		UNodeInfoBase_GraphWeaver::StaticClass(),*PinNameHelper.RealNodesType);
	RealNodesType->DefaultObject = UNodeInfoBase_GraphWeaver::StaticClass();
	
	UEdGraphPin* AllocateSizePin = CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Int,
		*PinNameHelper.AllocateSize);
	K2Schema->SetPinAutogeneratedDefaultValue(AllocateSizePin, TEXT("0"));
	
	CreatePin(EGPD_Output, UEdGraphSchema_K2::PC_Object,
		UGraphView::StaticClass(), *PinNameHelper.ReturnValue);

	CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Struct,
		FConstructConfig::StaticStruct(), *PinNameHelper.ConstructConfig);
	
	if (ENodeAdvancedPins::NoPins == AdvancedPinDisplay)
	{
		AdvancedPinDisplay = ENodeAdvancedPins::Hidden;
	}
}

void UK2Node_SpawnGraphView::PinDefaultValueChanged(UEdGraphPin* Pin)
{
	if (UserGuid != GetDefault<UGraphWeaverPerUserGuid>()->UserGuid)
	{
		
		if (Pin == FindPinChecked(PinNameHelper.WayToDealSameNode))
		{
			UEnum* WayToDealSameNodeEnum = StaticEnum<NAWayToDealSameGraphNode::EWayToDealSameGraphNode>();
			if (IndexValueOfWayToDealSameNode >= 0)
				Pin->DefaultValue = WayToDealSameNodeEnum->GetNameStringByIndex(IndexValueOfWayToDealSameNode);
			else
				Pin->DefaultValue = WayToDealSameNodeEnum->GetNameStringByIndex(0);
		}
		if (Pin->PinName.ToString() == PinNameHelper.GraphViewName)
			Pin->DefaultValue = OldGraphViewName;
		if (Pin->PinName.ToString() == PinNameHelper.LinkViewName)
			Pin->DefaultValue = OldViewLinkName;
		if (Pin->PinName.ToString() == PinNameHelper.RealNodesType)
			Pin->DefaultObject = NodeInfoBase.Get();
		if (Pin->PinName.ToString() == PinNameHelper.AllocateSize)
			Pin->DefaultValue = FString::FromInt(OldAllocateSize);
		if (Pin->PinName.ToString() == PinNameHelper.ConstructConfig_NamingOfRules)
			Pin->DefaultValue = ConstructConfigNamingOfRules == true ? TEXT("true") : TEXT("false");
		if (Pin->PinName.ToString() == PinNameHelper.ConstructConfig_Precision)
			Pin->DefaultValue = FString::FromInt(ConstructConfigPrecision);
		return ;
	}
	
	if (PINNAME == PinNameHelper.WayToDealSameNode)
	{
		IndexValueOfWayToDealSameNode = StaticEnum<NAWayToDealSameGraphNode::EWayToDealSameGraphNode>()->
			GetIndexByNameString(Pin->DefaultValue);
	}
}

void UK2Node_SpawnGraphView::PostPlacedNewNode()
{
	ResetRedoUndo();
	UserGuid = GetDefault<UGraphWeaverPerUserGuid>()->UserGuid;
	UpdateGraphViewName();
	UpdateLinkNameForThisNode();
	AllGraphViewArray::Get().AddView(this);
	RedoUndo.AddNewOperation();
	//DelayLinkChild_Link();
	//此时已经有Blueprint的父亲关系了，只是Blueprint的Nodes还没有把新创建的节点添加进来
}

void UK2Node_SpawnGraphView::PostPasteNode()
{
	ResetRedoUndo();
	UserGuid = GetDefault<UGraphWeaverPerUserGuid>()->UserGuid;
	UpdateGraphViewName();
	UpdateLinkNameForThisNode();
	AllGraphViewArray::Get().AddView(this);
	RedoUndo.AddNewOperation();
}

void UK2Node_SpawnGraphView::ReconstructNode()
{
	ResetRedoUndo();
	if (!UserGuid.IsValid())[[unlikely]]
	{
		UserGuid = GetDefault<UGraphWeaverPerUserGuid>()->UserGuid;
		UpdateGraphViewName();
		UpdateLinkNameForThisNode();
	}
	
	if (UserGuid != GetDefault<UGraphWeaverPerUserGuid>()->UserGuid)
	{
		TArray<UEdGraphPin*> OldPins(Pins);
		Pins.Reset();
		ErrorMsg.Empty();
		AllocateDefaultPins();
		RestoreSplitPins(OldPins);
		RewireOldPinsToNewPins(OldPins, Pins, {});
		PostReconstructNode();
		CopyPinValueFromOldView();
		GetBlueprint()->Status = BS_Dirty;
		GetGraph()->NotifyNodeChanged(this);
		return ;
	}
	
	TArray<UEdGraphPin*> OldPins(Pins);
	ErrorMsg.Reset();
	Pins.Reset();
	AllocateDefaultPins();
	RestoreSplitPins(OldPins);
	TMap<UEdGraphPin*, UEdGraphPin*> NewPinsToOldPins;
	RewireOldPinsToNewPins(OldPins, Pins, &NewPinsToOldPins);
	PostReconstructNode();
	AllGraphViewArray::Get().AddView(this);
	GetBlueprint()->Status = BS_Dirty;
	GetGraph()->NotifyNodeChanged(this);
}

void UK2Node_SpawnGraphView::DestroyNode()
{
	if (UserGuid != GetDefault<UGraphWeaverPerUserGuid>()->UserGuid)//不是自己创建的,没有权力销毁
		return ;
	
	RedoUndo.AddNewOperation();
	AllGraphViewArray::Get().RemoveView(this);
	for (auto NodePair : AllGraphNodeArray::Get().GetAllNodes())
	{
		auto Node = NodePair.Value.Get();
		if (IsValid(Node))
		{
			if (Node->GetGraphViewNamePin()->DefaultValue == GetGraphViewNamePin()->DefaultValue)
			{
				Node->GetViewLinkNamePin()->DefaultValue.Reset();
				Node->GetBlueprint()->Status = BS_Dirty;
				Node->GetGraph()->NotifyNodeChanged(Node);
			}
		}
	}
	Super::DestroyNode();
}

void UK2Node_SpawnGraphView::ValidateNodeDuringCompilation(class FCompilerResultsLog& MessageLog) const
{
	Super::ValidateNodeDuringCompilation(MessageLog);

#ifdef GraphWeaverTestCode
	TArray<FString> DeletedName;
	GraphWeaverLogStart();
	UE_LOG(GraphWeaverLog, Log, TEXT("UK2Node_SpawnGraphView::ValidateNodeDuringCompilation"))
	for (auto View : AllGraphViewArray::Get().GetAllViews())
	{
		if (IsValid(View.Value.Get()))
			UE_LOG(GraphWeaverLog, Log, TEXT("ViewName: %s"), *View.Key)
		else
			DeletedName.Emplace(View.Key);
	}
	if (DeletedName.Num() > 0)
	{
		UE_LOG(GraphWeaverLog, Log, TEXT("DeletedViewName:"))
		for (auto& Name : DeletedName)
			UE_LOG(GraphWeaverLog, Log, TEXT("%s"), *Name)
	}
	GraphWeaverLogEnd();
	EMPTY_LOG_UK2NODE()
#endif
}

void UK2Node_SpawnGraphView::ExpandNode(class FKismetCompilerContext& CompilerContext, UEdGraph* SourceGraph)
{
	Super::ExpandNode(CompilerContext, SourceGraph);

	bool HasError = false;//当一个占位工具就行
	if (HasError == true)[[unlikely]]
	{
		Error:
		UK2Node_CallFunction* NonFun = CompilerContext.SpawnIntermediateNode<UK2Node_CallFunction>(this, SourceGraph);
		NonFun->FunctionReference.SetExternalMember(GET_FUNCTION_NAME_CHECKED(UFunctionForUK2Node, NonFunction), UFunctionForUK2Node::StaticClass());
		NonFun->AllocateDefaultPins();

		CompilerContext.MovePinLinksToIntermediate(*GetExecPin(), *NonFun->GetExecPin());
		CompilerContext.MovePinLinksToIntermediate(*GetThenPin(), *NonFun->GetThenPin());
		BreakAllNodeLinks();
		return ;
	}
	
	UK2Node_Self* self = CompilerContext.SpawnIntermediateNode<UK2Node_Self>(this, SourceGraph);
	self->AllocateDefaultPins();

	UK2Node_CallFunction* SpawnViewAndSet = CompilerContext.SpawnIntermediateNode<UK2Node_CallFunction>(this, SourceGraph);
	SpawnViewAndSet->FunctionReference.SetExternalMember(GET_FUNCTION_NAME_CHECKED(
		UFunctionForUK2Node, SpawnViewAndSetBasicProperty), UFunctionForUK2Node::StaticClass());
	SpawnViewAndSet->AllocateDefaultPins();

	self->FindPinChecked(TEXT("Self"))->MakeLinkTo(SpawnViewAndSet->FindPinChecked(TEXT("Outer")));

	CompilerContext.MovePinLinksToIntermediate(*GetExecPin(), *SpawnViewAndSet->GetExecPin());
	
	if (GetViewLinkNamePin() == nullptr)[[unlikely]]
		goto Error;
	CompilerContext.MovePinLinksToIntermediate(*GetViewLinkNamePin(),
		*SpawnViewAndSet->FindPinChecked(TEXT("ViewLinkName")));

	if (GetGraphViewNamePin() == nullptr)[[unlikely]]
		goto Error;
	CompilerContext.MovePinLinksToIntermediate(*GetGraphViewNamePin(),
		*SpawnViewAndSet->FindPinChecked(TEXT("GraphViewName")));

	
	CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(PinNameHelper.WayToDealSameNode),
		*SpawnViewAndSet->FindPinChecked(TEXT("WayToDealSameNode")));
	CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(PinNameHelper.RealNodesType),
		*SpawnViewAndSet->FindPinChecked(TEXT("RealNodesType")));
	CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(PinNameHelper.AllocateSize),
		*SpawnViewAndSet->FindPinChecked(TEXT("AllocateSize")));
	auto ConstructConfigPin = FindPinChecked(PinNameHelper.ConstructConfig);
	if (ConstructConfigPin->SubPins.Num() > 0)
	{
		UK2Node_MakeStruct* ConfigStruct = CompilerContext.SpawnIntermediateNode<UK2Node_MakeStruct>(this, SourceGraph);
		ConfigStruct->StructType = FConstructConfig::StaticStruct();
		ConfigStruct->bMadeAfterOverridePinRemoval = true;
		ConfigStruct->AllocateDefaultPins();
		CompilerContext.MovePinLinksToIntermediate(
			*FindPinChecked(PinNameHelper.ConstructConfig + "_" + PinNameHelper.ConstructConfig_NamingOfRules),
			*ConfigStruct->FindPinChecked(PinNameHelper.ConstructConfig_NamingOfRules));
		CompilerContext.MovePinLinksToIntermediate(
			*FindPinChecked(PinNameHelper.ConstructConfig + "_" + PinNameHelper.ConstructConfig_Precision),
			*ConfigStruct->FindPinChecked(PinNameHelper.ConstructConfig_Precision));
		ConfigStruct->FindPinChecked(TEXT("ConstructConfig"))->MakeLinkTo(SpawnViewAndSet->FindPinChecked(TEXT("ConstructConfig")));
	}
	else
		CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(PinNameHelper.ConstructConfig), *SpawnViewAndSet->FindPinChecked(TEXT("ConstructConfig")));
	CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(PinNameHelper.ReturnValue),
		*SpawnViewAndSet->GetReturnValuePin());
	CompilerContext.MovePinLinksToIntermediate(*GetThenPin(),
		*SpawnViewAndSet->GetThenPin());
	BreakAllNodeLinks();
}


void UK2Node_SpawnGraphView::GetPinHoverText(const UEdGraphPin& Pin, FString& HoverTextOut) const
{
	const UEdGraphSchema_K2* SchemaHelper = GetDefault<UEdGraphSchema_K2>();
	if (UEdGraphPin* GraphViewNamePin = GetGraphViewNamePin())
	{
		SchemaHelper->ConstructBasicPinTooltip(*GraphViewNamePin, NSLOCTEXT("GraphWeaver", "GraphViewNamePinToolTip",
					"Automatically generate a random string with a length of 5, which is used to make GraphNode point to itself."),
			GraphViewNamePin->PinToolTip);
	}

	if (UEdGraphPin* NamingOfRulesPin = FindPin(*(PinNameHelper.ConstructConfig + PinNameHelper.ConstructConfig_NamingOfRules), EGPD_Input))
		SchemaHelper->ConstructBasicPinTooltip(*NamingOfRulesPin,
			NSLOCTEXT("GraphWeaver", "NamingOfRulesPinTooltip", "If you want to use the Names method for construction but do not wish to follow a structured \n"
													  "naming convention, set this option to false to reduce memory usage; otherwise, set it to true. "
													  "\nImproper configuration may significantly degrade construction performance. "
													  "\nNote: This option only takes effect when using the Names construction method."),
													  NamingOfRulesPin->PinToolTip);

	if (UEdGraphPin* PrecisionPin = FindPin(*(PinNameHelper.ConstructConfig + PinNameHelper.ConstructConfig_Precision), EGPD_Input))
		SchemaHelper->ConstructBasicPinTooltip(*PrecisionPin,
		NSLOCTEXT("GraphWeaver", "PrecisionPinTooltip", "How many characters at the beginning of a name define a clan (family).\n"
													"For example:\n"
													"If you have names like AA2, AA3, BB2, BB3, then the Precision value should be 2.\n"
													"If you have AA1 and AB2, the Precision can be either 1 (using just A) or 2 (using AA and AB).\n"
													"Note: This option only takes effect when the construction method is set to Names and NamingOfRules is true.\n"
													"If this value exceeds the length of a given name, the entire name will be used.\n"
													"If the value is less than 1, it defaults to 1."),
		PrecisionPin->PinToolTip);

	if (UEdGraphPin* AllocatePin = FindPinChecked(*PinNameHelper.AllocateSize))
		SchemaHelper->ConstructBasicPinTooltip(*AllocatePin,
		NSLOCTEXT("GraphWeaver", "AllocatePinToolTip", "The approximate number of 'GraphNode's you intend to include in this 'GraphView'. \n "
												   "For example, if you plan to add 10 'GraphNode's (excluding the root node inherent to 'GraphView') to this 'GraphView', \n "
													"you can specify 10 or a larger capacity. This allows the graph construction process to be slightly faster."),
													AllocatePin->PinToolTip);

	if (UEdGraphPin* WayToDealSameNodePin = FindPinChecked(*PinNameHelper.WayToDealSameNode))
		SchemaHelper->ConstructBasicPinTooltip(*WayToDealSameNodePin,NSLOCTEXT("GraphWeaver", "WayToDealSameNodePinToolTip",
				"How do you want to be notified when a 'GraphNode' is added to the 'GraphView' multiple times?"),
													WayToDealSameNodePin->PinToolTip);
	
	Super::GetPinHoverText(Pin, HoverTextOut);
}

FText UK2Node_SpawnGraphView::GetMenuCategory() const
{
	return NSLOCTEXT("GraphWeaver", "ViewMenuCategory", "GraphWeaver");
}

void UK2Node_SpawnGraphView::GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const
{
	UClass* ActionKey = GetClass();
	if (ActionRegistrar.IsOpenForRegistration(ActionKey))
	{
		UBlueprintNodeSpawner* NodeSpawner = UBlueprintNodeSpawner::Create(ActionKey);
		check(NodeSpawner != nullptr);
		ActionRegistrar.AddBlueprintAction(ActionKey, NodeSpawner);
	}
}

bool UK2Node_SpawnGraphView::ShouldShowNodeProperties() const
{
	return true;
}

FText UK2Node_SpawnGraphView::GetNodeTitle(ENodeTitleType::Type TitleType) const
{
	return NSLOCTEXT("GraphWeaver" ,"SpawnView", "SpawnGraphView");
}

FSlateIcon UK2Node_SpawnGraphView::GetIconAndTint(FLinearColor& OutColor) const
{
	static FSlateIcon Icon(FAppStyle::GetAppStyleSetName(), "GraphEditor.SpawnActor_16x");
	return Icon;
}

FText UK2Node_SpawnGraphView::GetTooltipText() const
{
	return NSLOCTEXT("GraphWeaver", "ViewToolTip", "A central controller for managing all node information");
}


#undef LLOCTEXT_NAMESPACE









#define LLOCTEXT_NAMESPACE "GraphNodeKN"

UEdGraphPin* UK2Node_SpawnGraphNode::GetGraphViewNamePin() const
{
	for (auto Pin : Pins)
	{
		if (Pin->PinName.ToString() == PinNameHelper.GraphViewName)
			return Pin;
	}
	return nullptr;
}

UEdGraphPin* UK2Node_SpawnGraphNode::GetViewLinkNamePin() const
{
	for (auto Pin : Pins)
	{
		if (PINNAME == PinNameHelper.ViewLinkName)
			return Pin;
	}
	return nullptr;
}

UEdGraphPin* UK2Node_SpawnGraphNode::GetNodeNamePin() const
{
	for (auto Pin : Pins)
	{
		if (PINNAME == PinNameHelper.NodeName)
			return Pin;
	}
	return nullptr;
}

void UK2Node_SpawnGraphNode::ResetRedoUndo()
{
	RedoUndoNewTop = 0;
	RedoUndoOldTop = 0;
}


void UK2Node_SpawnGraphNode::UpdateHiddenNodeName()
{
	Again:
	FString Name = GenerateRandomString(5);
	if (AllGraphNodeArray::Get().GetAllNodes().Contains(Name))
		goto Again;
	GetNodeNamePin()->DefaultValue = Name;
}

void UK2Node_SpawnGraphNode::CopyPinValueFromOldView()
{
	if (GetGraphViewNamePin() != nullptr)
		OldGraphViewName = GetGraphViewNamePin()->DefaultValue;
	for (auto Pin : Pins)
	{
		if (PINNAME == PinNameHelper.NamesInput)
		{
			for (auto SubPin : Pin->SubPins)
			{
				if (SubPin->PinName.ToString() == PinNameHelper.NamesInput_SelfName)
				{
					OldNamesInputSelfName = SubPin->DefaultValue;
					break ;
				}
			}
		}
	}
}

void UK2Node_SpawnGraphNode::PreEditUndo()
{
	Super::PreEditUndo();
	RedoUndoOldTop = RedoUndoNewTop;
}

void UK2Node_SpawnGraphNode::PostEditUndo()
{
	Super::PostEditUndo();
	auto Changed = RedoUndo.Handle();
	if (Changed == false)
		return ;
	
	{
		bool Find = false;
		TArray<UEdGraph*> AllGraph;
		GetBlueprint()->GetAllGraphs(AllGraph);
		for (auto Graph : AllGraph)
		{
			for (auto Node : Graph->Nodes)
			{
				if (UK2Node_SpawnGraphNode* SpawnNode = Cast<UK2Node_SpawnGraphNode>(Node) ; SpawnNode)
				{
					if (SpawnNode == this)
					{
						Find = true;
						break ;
					}
				}
			}
			if (Find == true)
				break ;
		}
		if (Find == true)
		{
			AllGraphNodeArray::Get().AddNode(this);
			return ;
		}
		AllGraphNodeArray::Get().RemoveNode(this);
	}
}

void UK2Node_SpawnGraphNode::AllocateDefaultPins()
{
	const UEdGraphSchema_K2* Schema = GetDefault<UEdGraphSchema_K2>();
	
	CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Exec, UEdGraphSchema_K2::PN_Execute);
	CreatePin(EGPD_Output, UEdGraphSchema_K2::PC_Exec, UEdGraphSchema_K2::PN_Then);

	UEdGraphPin* AutoBuildPin = CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Boolean,
		*PinNameHelper.AutoBuild);
	AutoBuildPin->bHidden = true;
	Schema->SetPinAutogeneratedDefaultValue(AutoBuildPin, AutoBuild ? TEXT("true") : TEXT("false"));

	CreatePin(EGPD_Output, UEdGraphSchema_K2::PC_Object,
		UGraphNode::StaticClass(), *PinNameHelper.ReturnValue);

	CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_String, *PinNameHelper.GraphViewName);
	CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Struct, FNamesInputNode::StaticStruct(),
		*PinNameHelper.NamesInput);
	auto ViewLinkNamePin = CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_String, *PinNameHelper.ViewLinkName);
#ifndef GraphWeaverTestCode
	ViewLinkNamePin->bHidden = true;
#endif

	auto NodeNamePin = CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_String, *PinNameHelper.NodeName);
#ifndef GraphWeaverTestCode
	NodeNamePin->bHidden = true;
#endif
}

void UK2Node_SpawnGraphNode::PinDefaultValueChanged(UEdGraphPin* Pin)
{
	if (UserGuid != GetDefault<UGraphWeaverPerUserGuid>()->UserGuid)
	{
		if (PINNAME == PinNameHelper.GraphViewName)
			Pin->DefaultValue = OldGraphViewName;
		if (PINNAME == PinNameHelper.NamesInput_SelfName)
			Pin->DefaultValue = OldNamesInputSelfName;
		return ;
	}
	if (PINNAME == PinNameHelper.GraphViewName)
	{
		//RedoUndo.AddNewOperation();
		//CopyPinValueFromOldView();
		if (AllGraphViewArray::Get().GetAllViews().Contains(Pin->DefaultValue))
		{
			auto TargetView = AllGraphViewArray::Get().GetAllViews().Find(Pin->DefaultValue)->Get();
			if (IsValid(TargetView))
			{
				GetViewLinkNamePin()->DefaultValue = TargetView->GetViewLinkNamePin()->DefaultValue;
				return ;
			}
		}
		GetViewLinkNamePin()->DefaultValue.Reset();
	}
}

void UK2Node_SpawnGraphNode::PostPlacedNewNode()
{
	UserGuid = GetDefault<UGraphWeaverPerUserGuid>()->UserGuid;
	ResetRedoUndo();
	UpdateHiddenNodeName();
	AllGraphNodeArray::Get().AddNode(this);
	RedoUndo.AddNewOperation();
}

void UK2Node_SpawnGraphNode::PostPasteNode()
{
	ResetRedoUndo();
	if (UserGuid != GetDefault<UGraphWeaverPerUserGuid>()->UserGuid)
	{
		GetGraphViewNamePin()->DefaultValue.Reset();
		GetViewLinkNamePin()->DefaultValue.Reset();
	}
	UserGuid = GetDefault<UGraphWeaverPerUserGuid>()->UserGuid;
	UpdateHiddenNodeName();
	AllGraphNodeArray::Get().AddNode(this);
	RedoUndo.AddNewOperation();
}

void UK2Node_SpawnGraphNode::ReconstructNode()
{
	ResetRedoUndo();
	CopyPinValueFromOldView();
	if (!UserGuid.IsValid())[[unlikely]]
		UserGuid = GetDefault<UGraphWeaverPerUserGuid>()->UserGuid;
	if (UserGuid != GetDefault<UGraphWeaverPerUserGuid>()->UserGuid)
	{
		TArray<UEdGraphPin*> OldPin(Pins);
		ErrorMsg.Reset();
		Pins.Reset();
		AllocateDefaultPins();
		RestoreSplitPins(OldPin);
		RewireOldPinsToNewPins(OldPin, Pins, {});
		PostReconstructNode();
		GetBlueprint()->Status = BS_Dirty;
		GetGraph()->NotifyNodeChanged(this);
		return ;
	}
	TArray<UEdGraphPin*> OldPins(Pins);
	ErrorMsg.Reset();
	Pins.Reset();
	AllocateDefaultPins();
	RestoreSplitPins(OldPins);
	RewireOldPinsToNewPins(OldPins, Pins, {});
	PostReconstructNode();
	AllGraphNodeArray::Get().AddNode(this);
	GetBlueprint()->Status = BS_Dirty;
	GetGraph()->NotifyNodeChanged(this);
}

void UK2Node_SpawnGraphNode::DestroyNode()
{
	if (UserGuid != GetDefault<UGraphWeaverPerUserGuid>()->UserGuid)
		return ;
	RedoUndo.AddNewOperation();
	AllGraphNodeArray::Get().RemoveNode(this);
	Super::DestroyNode();
}

void UK2Node_SpawnGraphNode::PostEditChangeProperty(struct FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	if (UserGuid != GetDefault<UGraphWeaverPerUserGuid>()->UserGuid)
		return ;
	if (PropertyChangedEvent.Property && PropertyChangedEvent.Property->GetFName() == FindPinChecked(PinNameHelper.AutoBuild)->PinName)
	{
		// 查找 AutoBuild 引脚并更新其默认值
		if (UEdGraphPin* AutoBuildPin = FindPinChecked(PinNameHelper.AutoBuild))
		{
			AutoBuildPin->DefaultValue = AutoBuild ? TEXT("true") : TEXT("false");
		}
	}
}

void UK2Node_SpawnGraphNode::ValidateNodeDuringCompilation(class FCompilerResultsLog& MessageLog) const
{
	Super::ValidateNodeDuringCompilation(MessageLog);

	if (UserGuid != GetDefault<UGraphWeaverPerUserGuid>()->UserGuid)
		return ;

	bool HasError = false;
	if (!AllGraphViewArray::Get().GetAllViews().Contains(GetGraphViewNamePin()->DefaultValue))
	{
		// 抛出编译错误，@@会被替换为节点引用，可在编辑器中高亮
		MessageLog.Error(
			*NSLOCTEXT("GraphWeaverError", "SourceGraphViewNon","@@: "
			"'SourceGraphView' cannot be null. Please specify a valid GraphView object.").ToString(), this);
		HasError = true;
	}
	if (AllGraphViewArray::Get().GetAllViews().Contains(GetGraphViewNamePin()->DefaultValue))
	{
		auto TargetView = AllGraphViewArray::Get().GetAllViews().Find(GetGraphViewNamePin()->DefaultValue)->Get();
		if (!IsValid(TargetView))
		{
			MessageLog.Error(
				*NSLOCTEXT("GraphWeaverError", "SourceGraphViewNon","@@: 'SourceGraphView' Is Invalid.").ToString(), this);
			HasError = true;
		}
		if (IsValid(TargetView))
		{
			//做一次最后一层的防火
			if (TargetView->GetViewLinkNamePin()->DefaultValue != GetViewLinkNamePin()->DefaultValue)[[unlikely]]
			{
				MessageLog.Error(
					*NSLOCTEXT("GraphWeaver", "BodeUnknownError", "@@: An unknown error has occurred with this node. "
						"Please try deleting it and recreating it").ToString(), this);
				HasError = true;
			}
		}
	}
#ifdef GraphWeaverTestCode
	GraphWeaverLogStart();
	UE_LOG(GraphWeaverLog, Log, TEXT("UK2Node_SpawnGraphNode::ValidateNodeDuringCompilation"));
	if (HasError)
	{
		UE_LOG(GraphWeaverLog, Error, TEXT("ViewLinkName: %s"), *GetGraphViewNamePin()->DefaultValue)
		for (auto& View : AllGraphViewArray::Get().GetAllViews())
			UE_LOG(GraphWeaverLog, Error, TEXT("ViewName: %s"), *View.Key)
	}
	GraphWeaverLogEnd();
	EMPTY_LOG_UK2NODE()
#endif
}

void UK2Node_SpawnGraphNode::ExpandNode(class FKismetCompilerContext& CompilerContext, UEdGraph* SourceGraph)
{
	Super::ExpandNode(CompilerContext, SourceGraph);

	bool HasError = false;//当一个占位工具就行
	if (HasError == true)[[unlikely]]
	{
		Error:
		UK2Node_CallFunction* NonFun = CompilerContext.SpawnIntermediateNode<UK2Node_CallFunction>(this, SourceGraph);
		NonFun->FunctionReference.SetExternalMember(GET_FUNCTION_NAME_CHECKED(UFunctionForUK2Node, NonFunction), UFunctionForUK2Node::StaticClass());
		NonFun->AllocateDefaultPins();

		CompilerContext.MovePinLinksToIntermediate(*GetExecPin(), *NonFun->GetExecPin());
		CompilerContext.MovePinLinksToIntermediate(*GetThenPin(), *NonFun->GetThenPin());
		BreakAllNodeLinks();
		return ;
	}

	//检测GraphViewName名字是否对应一个GraphView
	if (!AllGraphViewArray::Get().GetAllViews().Contains(GetGraphViewNamePin()->DefaultValue))
		goto Error;

	//检测GraphViewName对应的GraphView是否还或者,也就是说是否被删除了
	if (AllGraphViewArray::Get().GetAllViews().Contains(GetGraphViewNamePin()->DefaultValue))
	{
		auto TargetView = AllGraphViewArray::Get().GetAllViews().Find(GetGraphViewNamePin()->DefaultValue)->Get();
		if (!IsValid(TargetView))
			goto Error;
		//if (IsValid(TargetView))
		if (TargetView->GetViewLinkNamePin()->DefaultValue != GetViewLinkNamePin()->DefaultValue)[[unlikely]]
			goto Error;
	}
	
	UK2Node_CallFunction* SpawnNodeAndSetBasicProperty = CompilerContext.SpawnIntermediateNode<UK2Node_CallFunction>(this, SourceGraph);
	SpawnNodeAndSetBasicProperty->FunctionReference.SetExternalMember(GET_FUNCTION_NAME_CHECKED(
		UFunctionForUK2Node, SpawnNodeAndSetBasicProperty), UFunctionForUK2Node::StaticClass());
	SpawnNodeAndSetBasicProperty->AllocateDefaultPins();
	
	UK2Node_Self* Self = CompilerContext.SpawnIntermediateNode<UK2Node_Self>(this, SourceGraph);
	Self->AllocateDefaultPins();

	UK2Node_CallFunction* CallMakeGraph = CompilerContext.SpawnIntermediateNode<UK2Node_CallFunction>(this, SourceGraph);
	CallMakeGraph->FunctionReference.SetExternalMember(GET_FUNCTION_NAME_CHECKED(
		UFunctionForUK2Node, CallProcessInformAuto), UFunctionForUK2Node::StaticClass());
	CallMakeGraph->AllocateDefaultPins();

	CompilerContext.MovePinLinksToIntermediate(*GetExecPin(),
		*SpawnNodeAndSetBasicProperty->GetExecPin());
	if (FindPinChecked(PinNameHelper.NamesInput)->SubPins.Num() > 0)
	{
		UK2Node_MakeStruct* NamesInputStruct = CompilerContext.SpawnIntermediateNode<UK2Node_MakeStruct>(this, SourceGraph);
		NamesInputStruct->StructType = FNamesInputNode::StaticStruct();
		NamesInputStruct->AllocateDefaultPins();

		CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(PinNameHelper.NamesInput_SelfName),
			*NamesInputStruct->FindPinChecked(PinNameHelper.NamesInput + "_" + PinNameHelper.NamesInput_SelfName));
		CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(PinNameHelper.NamesInput_ParentNames),
			*NamesInputStruct->FindPinChecked(PinNameHelper.NamesInput + "_" + PinNameHelper.NamesInput_ParentNames));
		CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(PinNameHelper.NamesInput_BroNames),
			*NamesInputStruct->FindPinChecked(PinNameHelper.NamesInput + "_" + PinNameHelper.NamesInput_BroNames));
		NamesInputStruct->FindPinChecked(TEXT("NamesInputNode"))->
							MakeLinkTo(SpawnNodeAndSetBasicProperty->FindPinChecked(TEXT("NamesInput")));
	}
	else
		CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(PinNameHelper.NamesInput),
			*SpawnNodeAndSetBasicProperty->FindPinChecked(TEXT("NamesInput")));

	Self->FindPinChecked(TEXT("Self"))->MakeLinkTo(SpawnNodeAndSetBasicProperty->FindPinChecked(TEXT("Outer")));
	SpawnNodeAndSetBasicProperty->GetThenPin()->MakeLinkTo(CallMakeGraph->GetExecPin());
	SpawnNodeAndSetBasicProperty->GetReturnValuePin()->MakeLinkTo(CallMakeGraph->FindPinChecked(TEXT("Target")));
	CompilerContext.MovePinLinksToIntermediate(*GetViewLinkNamePin(),
		*SpawnNodeAndSetBasicProperty->FindPinChecked(TEXT("ViewLinkName")));
	CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(PinNameHelper.AutoBuild),
		*CallMakeGraph->FindPinChecked(TEXT("Call")));
	CompilerContext.MovePinLinksToIntermediate(*GetThenPin(), *CallMakeGraph->GetThenPin());
	CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(PinNameHelper.ReturnValue),
		*SpawnNodeAndSetBasicProperty->GetReturnValuePin());

	BreakAllNodeLinks();
}

void UK2Node_SpawnGraphNode::GetPinHoverText(const UEdGraphPin& Pin, FString& HoverTextOut) const
{
	const UEdGraphSchema_K2* Schema = GetDefault<UEdGraphSchema_K2>();
	if (UEdGraphPin* NamesPin = FindPin(*PinNameHelper.NamesInput) ; NamesPin)
	{
		Schema->ConstructBasicPinTooltip(*NamesPin,
		NSLOCTEXT("GraphWeaver", "NamesInput", "For nodes that are siblings of each other, you only need to declare the sibling relationship in one direction—not both.\n"
										 "For example, if 'A1' and 'B1' are siblings, it is sufficient for either 'A1' to declare 'B1' as a sibling or for 'B1' to declare 'A1' as a sibling.\n"
										 "Do not have both 'A1' and 'B1' declare each other as siblings simultaneously, as this will cause relationship ambiguity or conflicts."),
			NamesPin->PinToolTip);
	}
	
	if (UEdGraphPin* NamesBroNamesPin = FindPin(*(PinNameHelper.NamesInput + "_BroNames")); NamesBroNamesPin)
	{
		Schema->ConstructBasicPinTooltip(*NamesBroNamesPin,
		NSLOCTEXT("GraphWeaver", "NamesInput_Bro", "For nodes that are siblings of each other, you only need to declare the sibling relationship in one direction—not both.\n"
										 "For example, if 'A1' and 'B1' are siblings, it is sufficient for either 'A1' to declare 'B1' as a sibling or for 'B1' to declare 'A1' as a sibling.\n"
										 "Do not have both 'A1' and 'B1' declare each other as siblings simultaneously, as this will cause relationship ambiguity or conflicts."),
			NamesBroNamesPin->PinToolTip);
	}

	if (UEdGraphPin* ViewNamePin = FindPin(PinNameHelper.GraphViewName) ; ViewNamePin)
	{
		Schema->ConstructBasicPinTooltip(*ViewNamePin,
			NSLOCTEXT("GraphWeaver", "GraphViewNamePinToolTip",
			"Used to point to a GraphView. Simply copy and paste the value directly from the 'GraphViewName' of the target GraphView."
			"\n Only GraphViews created by yourself can be found. It cannot be empty"),
			ViewNamePin->PinToolTip);
	}
	
	Super::GetPinHoverText(Pin, HoverTextOut);
}

void UK2Node_SpawnGraphNode::GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const
{
	UClass* ActionKey = GetClass();
	if (ActionRegistrar.IsOpenForRegistration(ActionKey))
	{
		UBlueprintNodeSpawner* NodeSpawner = UBlueprintNodeSpawner::Create(ActionKey);
		check(NodeSpawner != nullptr);
		ActionRegistrar.AddBlueprintAction(ActionKey, NodeSpawner);
	}
}

FText UK2Node_SpawnGraphNode::GetMenuCategory() const
{
	return NSLOCTEXT("GraphWeaver", "NodeMenuCategory", "GraphWeaver");
}

bool UK2Node_SpawnGraphNode::ShouldShowNodeProperties() const
{
	return true;
}

FText UK2Node_SpawnGraphNode::GetNodeTitle(ENodeTitleType::Type TitleType) const
{
	return NSLOCTEXT("GraphWeaver", "NodeTitleKey", "SpawnGraphNode");
}

FSlateIcon UK2Node_SpawnGraphNode::GetIconAndTint(FLinearColor& OutColor) const
{
	static FSlateIcon Icon(FAppStyle::GetAppStyleSetName(), "GraphEditor.SpawnActor_16x");
	return Icon;
}

FText UK2Node_SpawnGraphNode::GetTooltipText() const
{
	return NSLOCTEXT("GraphWeaver", "NodeGetTooltipText", "A node specifically designed for generating GraphNode");
}


#undef LLOCTEXT_NAMESPACE




#define LLOCTEXT_NAMESPACE "DCStructKN"


UEdGraphPin* UK2Node_GetDCStruct::GetReturnValuePin() const
{
	for(auto Pin : Pins)
		if (Pin->PinName.ToString() == PinNameHelper.ReturnValue)
			return Pin;
	return nullptr;
}

UEdGraphPin* UK2Node_GetDCStruct::GetDCWrapperPin() const
{
	for (auto Pin : Pins)
		if (Pin->PinName.ToString() == PinNameHelper.DCWrapper)
			return Pin;
	return nullptr;
}

TArray<UEdGraphPin*> UK2Node_GetDCStruct::GetOldPinsExpectReturnValuePin()
{
	TArray<UEdGraphPin*> rr;
	rr.Reserve(Pins.Num() - 1);
	for (auto Pin : Pins)
	{
		if (PINNAME != PinNameHelper.ReturnValue)
			rr.Emplace(Pin);
	}
	return rr;
}

void UK2Node_GetDCStruct::BuildReturnValuePinByDCWrapperPin()
{
	auto DCWrapperPin = GetDCWrapperPin();
	if (!IsValid(DCWrapperPin->DefaultObject))
		return ;
	UClass* Class = Cast<UClass>(DCWrapperPin->DefaultObject);
	auto DCStructType = const_cast<UDCWrapper_GraphWeaver*>(GetDefault<UDCWrapper_GraphWeaver>(Class))->GetStructType();
	if (!IsValid(DCStructType))[[unlikely]]
		return ;
	FCreatePinParams Params;
	Params.ContainerType = EPinContainerType::Array;
	CreatePin(EGPD_Output, UEdGraphSchema_K2::PC_Struct, DCStructType, *PinNameHelper.ReturnValue, Params);
}

FEditorLinkerTask UK2Node_GetDCStruct::WaitJoinInBlueprint()
{
	FPollAwaiter Wait(2.0, this);
	co_await Wait;
	BuildReturnValuePinByDCWrapperPin();
	co_return ;
}

void UK2Node_GetDCStruct::CopyPinValueFromOldView()
{
	OldDCWrapper = Cast<UDCWrapper_GraphWeaver>(GetDCWrapperPin()->DefaultObject.Get());
}

void UK2Node_GetDCStruct::AllocateDefaultPins()
{
	CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Exec, UEdGraphSchema_K2::PN_Execute);
	
	CreatePin(EGPD_Output, UEdGraphSchema_K2::PC_Exec, UEdGraphSchema_K2::PN_Then);

	UEdGraphPin* DCWrapperPin = CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Class,
		UDCWrapper_GraphWeaver::StaticClass(), *PinNameHelper.DCWrapper);
	DCWrapperPin->DefaultObject = UDCWrapperForDefaultStruct_GraphWeaver::StaticClass();
	
	CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Object, UGraphView::StaticClass(),
		*PinNameHelper.GraphView);
}

void UK2Node_GetDCStruct::PinDefaultValueChanged(UEdGraphPin* Pin)
{
	if (UserGuid != GetDefault<UGraphWeaverPerUserGuid>()->UserGuid)
	{
		if (PINNAME == PinNameHelper.DCWrapper)
			Pin->DefaultObject = OldDCWrapper.Get();
		return ;
	}
	if (PINNAME == PinNameHelper.DCWrapper)
	{
		TArray<UEdGraphPin*> OldPins(GetOldPinsExpectReturnValuePin());
		BreakAllNodeLinks();
		ErrorMsg.Reset();
		Pins.Reset();
		AllocateDefaultPins();
		RestoreSplitPins(OldPins);
		RewireOldPinsToNewPins(OldPins, Pins, {});
		BuildReturnValuePinByDCWrapperPin();
		GetBlueprint()->Status = BS_Dirty;
		GetGraph()->NotifyNodeChanged(this);
		return ;
	}
}

void UK2Node_GetDCStruct::PostPlacedNewNode()
{
	UserGuid = GetDefault<UGraphWeaverPerUserGuid>()->UserGuid;
	BuildReturnValuePinByDCWrapperPin();
}

void UK2Node_GetDCStruct::PostPasteNode()
{
	UserGuid = GetDefault<UGraphWeaverPerUserGuid>()->UserGuid;
}

void UK2Node_GetDCStruct::ReconstructNode()
{
	TArray<UEdGraphPin*> OldDefaultPins(GetOldPinsExpectReturnValuePin());
	TArray<UEdGraphPin*> OldReturnValuePin;
	auto ReturnValuePin = GetReturnValuePin();
	if (ReturnValuePin != nullptr)
		OldReturnValuePin.Emplace(ReturnValuePin);
	ErrorMsg.Reset();
	Pins.Reset();
	AllocateDefaultPins();
	BuildReturnValuePinByDCWrapperPin();
	RestoreSplitPins(OldDefaultPins);
	RewireOldPinsToNewPins(OldDefaultPins, Pins, {});
	if (OldReturnValuePin.Num() > 0)
		RewireOldPinsToNewPins(OldReturnValuePin, Pins, {});
	if (UserGuid != GetDefault<UGraphWeaverPerUserGuid>()->UserGuid)
		CopyPinValueFromOldView();
	GetBlueprint()->Status = BS_Dirty;
	GetGraph()->NotifyNodeChanged(this);
}


void UK2Node_GetDCStruct::DestroyNode()
{
	if (UserGuid != GetDefault<UGraphWeaverPerUserGuid>()->UserGuid)
		return ;
	Super::DestroyNode();
}

void UK2Node_GetDCStruct::ValidateNodeDuringCompilation(class FCompilerResultsLog& MessageLog) const
{
	Super::ValidateNodeDuringCompilation(MessageLog);
	
#ifdef GraphWeaverTestCode
	GraphWeaverLogStart();
	UE_LOG(GraphWeaverLog, Log, TEXT("UK2Node_GetDCStruct::ValidateNodeDuringCompilation"))
	GraphWeaverLogEnd();
	EMPTY_LOG_UK2NODE()
#endif

	auto WrapperPinValue = GetDCWrapperPin()->DefaultObject;

	//1.检测DCWrapper值是否为空
	if (!IsValid(WrapperPinValue))
	{
		MessageLog.Error(
			*NSLOCTEXT("GraphWeaverError", "GetDCStructError","@@: "
				"@@: The DCWrapper value cannot be empty").ToString(),
			this  // 传入节点指针用于错误定位
		);
	}
	
	if (IsValid(WrapperPinValue))
	{
		UClass* WrapperType = Cast<UClass>(WrapperPinValue);

		//2.检测DCWrapper里面是否有提供正确的DCStruct,也就是说
		//UDCWrapper_GraphWeaver里面的函数GetStructType()的返回值是否正确
		auto StructType = const_cast<UDCWrapper_GraphWeaver*>(GetDefault<UDCWrapper_GraphWeaver>(WrapperType))->GetStructType();
		if (!IsValid(StructType))
		{
			MessageLog.Error(*NSLOCTEXT("GraphWeaverError", "StructTypeNon",
				"@@: The 'DCStruct' value specified by 'DCWrapper' is null. "
				"Please check the 'GetStructType' function corresponding to the 'DCWrapper'").ToString(),
				this);
		}

		//3.检查DCWrapper里面是否有名为GetDCStruct_ + 类名 的函数,例如GetDCStruct_UDCWrapperForDefaultStruct_GraphWeaver()
		FString GetDCStructFuncName = "GetDCStruct_" + UFunctionForUK2Node::GetClassCPPNameFromDefaultObject(
			WrapperType->GetDefaultObjectName().ToString());
		UFunction* Function = WrapperType->FindFunctionByName(*GetDCStructFuncName);
		if (!IsValid(Function))
		{
			MessageLog.Error(*NSLOCTEXT("GraphWeaverError", "FunctionNon",
				"@@: I cannot find the corresponding function 'GetDCStruct_'+DCWrapper class name in 'DCWrapper'").ToString(),
				this);
		}

		//4.检测GetDCStruct函数里面是否有一个继承自UGraphView的参数
		if (IsValid(Function))
		{
			bool Find = false;
			for (TFieldIterator<FObjectPropertyBase> It(Function) ; It ; ++It)
			{
				FObjectPropertyBase* Property = *It;
				if (Property->PropertyClass && Property->PropertyClass->IsChildOf(UGraphView::StaticClass()))
				{
					Find = true;
					break ;
				}
			}
			if (Find == false)
			{
				MessageLog.Error(*NSLOCTEXT("GraphWeaverError", "FunctionParameterMissing",
					"@@: The function 'GetDCStruct' is missing a parameter that is expected to inherit from UGraphView").ToString(),
					this);
			}
		}

		//5.检查GetDCStruct是否是static的
		if (IsValid(Function))
		{
			if ((Function->FunctionFlags & EFunctionFlags::FUNC_Static) == 0)
			{
				MessageLog.Error(*NSLOCTEXT("GraphWeaverError", "FuncIsNotStatic",
					"@@: The function 'GetDCStruct' does not have the 'static' tag").ToString(),
					this);
			}
		}
	}
}


void UK2Node_GetDCStruct::ExpandNode(class FKismetCompilerContext& CompilerContext, UEdGraph* SourceGraph)
{
	Super::ExpandNode(CompilerContext, SourceGraph);

#ifdef GraphWeaverTestCode
	GraphWeaverLogStart();
	UE_LOG(GraphWeaverLog, Log, TEXT("UK2Node_GetDCStruct::ExpandNode"))
	GraphWeaverLogEnd()
	EMPTY_LOG_UK2NODE()
#endif
	
	bool HasError = false;//当一个占位工具就行
	if (HasError == true)[[unlikely]]
	{
		Error:
		UK2Node_CallFunction* NonFun = CompilerContext.SpawnIntermediateNode<UK2Node_CallFunction>(this, SourceGraph);
		NonFun->FunctionReference.SetExternalMember(GET_FUNCTION_NAME_CHECKED(UFunctionForUK2Node, NonFunction), UFunctionForUK2Node::StaticClass());
		NonFun->AllocateDefaultPins();

		CompilerContext.MovePinLinksToIntermediate(*GetExecPin(), *NonFun->GetExecPin());
		CompilerContext.MovePinLinksToIntermediate(*GetThenPin(), *NonFun->GetThenPin());
		BreakAllNodeLinks();
		return ;
	}

	//1.检查值是否为空
	auto WrapperPinValue = GetDCWrapperPin()->DefaultObject;
	if (!IsValid(WrapperPinValue))
		goto Error;
	
	UClass* WrapperType = Cast<UClass>(WrapperPinValue);

	//2.检查GetStructType返回值是否有效
	auto StructType = const_cast<UDCWrapper_GraphWeaver*>(GetDefault<UDCWrapper_GraphWeaver>(WrapperType))->GetStructType();
	if (!IsValid(StructType))[[unlikely]]
		goto Error;
	
	//3.检查GetDCStruct函数是否为空
	FString GetDCStructFuncName = "GetDCStruct_" + UFunctionForUK2Node::GetClassCPPNameFromDefaultObject(WrapperType->GetDefaultObjectName().ToString());
	UFunction* Function = WrapperType->FindFunctionByName(*GetDCStructFuncName);
	if (!IsValid(Function))
		goto Error;

	//4.检测GetDCStruct函数是否有一个继承自UGraphView的参数
	FString ViewName;
	for (TFieldIterator<FObjectPropertyBase> It(Function) ; It ; ++It)
	{
		FObjectPropertyBase* Property = *It;
		if (Property->PropertyClass && Property->PropertyClass->IsChildOf(UGraphView::StaticClass()))
		{
			ViewName = Property->GetName();
			break ;
		}
	}
	if (ViewName.IsEmpty())
		goto Error;

	//5.检测函数是否是static的
	if ((Function->FunctionFlags & EFunctionFlags::FUNC_Static) == 0)
		goto Error;
	
	UK2Node_CallFunction* GetDCStruct = CompilerContext.SpawnIntermediateNode<UK2Node_CallFunction>(this, SourceGraph);
	GetDCStruct->FunctionReference.SetExternalMember(*GetDCStructFuncName, WrapperType);
	GetDCStruct->AllocateDefaultPins();

	CompilerContext.MovePinLinksToIntermediate(*GetExecPin(), *GetDCStruct->GetExecPin());
	CompilerContext.MovePinLinksToIntermediate(*GetThenPin(), *GetDCStruct->GetThenPin());
	CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(*PinNameHelper.GraphView), *GetDCStruct->FindPinChecked(ViewName));
	CompilerContext.MovePinLinksToIntermediate(*GetReturnValuePin(), *GetDCStruct->GetReturnValuePin());

	BreakAllNodeLinks();
}
void UK2Node_GetDCStruct::GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const
{
	UClass* ActionKey = GetClass();
	if (ActionRegistrar.IsOpenForRegistration(ActionKey))
	{
		UBlueprintNodeSpawner* NodeSpawner = UBlueprintNodeSpawner::Create(ActionKey);
		check(NodeSpawner != nullptr);
		ActionRegistrar.AddBlueprintAction(ActionKey, NodeSpawner);
	}
}

FText UK2Node_GetDCStruct::GetMenuCategory() const
{
	return NSLOCTEXT("GraphWeaver", "GetDCStructMenuCategory", "GraphWeaver");
}

FText UK2Node_GetDCStruct::GetNodeTitle(ENodeTitleType::Type TitleType) const
{
	return NSLOCTEXT("GraphWeaver", "GetDCStructNodeTitleKey", "GetDCStruct");
}

FSlateIcon UK2Node_GetDCStruct::GetIconAndTint(FLinearColor& OutColor) const
{
	static FSlateIcon Icon(FAppStyle::GetAppStyleSetName(), "GraphEditor.SpawnActor_16x");
	return Icon;
}

FText UK2Node_GetDCStruct::GetTooltipText() const
{
	return NSLOCTEXT("GraphWeaver", "GetTooltipText",
	"Retrieve the corresponding data from each 'NodeInfo' for serialization.");
}


void UK2Node_DCStructDeserialize::BuildDCStructArrayPinByWrapperPin()
{
	auto Wrapper = static_cast<UClass*>(FindPinChecked(*PinNameHelper.WrapperName)->DefaultObject);
	if (Wrapper == nullptr)
		return ;
	UScriptStruct* StructType = const_cast<UDCWrapper_GraphWeaver*>(GetDefault<UDCWrapper_GraphWeaver>(Wrapper))->GetStructType();
	FCreatePinParams Params;
	Params.ContainerType = EPinContainerType::Array;
	auto PreDCStructPin = CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Struct, StructType, *PinNameHelper.DCStructName, Params);
	PreDCStructPin->PinType.bIsReference = true;
}

TArray<UEdGraphPin*> UK2Node_DCStructDeserialize::GetDefaultPins()
{
	TArray<UEdGraphPin*> r;
	r.Reserve(DefaultPinsNames.Num());
	for (int i = 0; i < DefaultPinsNames.Num(); i++)
	{
		for (auto Pin : Pins)
		{
			if (Pin->PinName == DefaultPinsNames[i])
			{
				r.Emplace(Pin);
				break ;
			}
		}
	}
	return r;
}

void UK2Node_DCStructDeserialize::UpdateDefaultPins()
{
	DefaultPins = GetDefaultPins();
}

void UK2Node_DCStructDeserialize::FixupDefaultPins()
{
	RestoreSplitPins(DefaultPins);
	RewireOldPinsToNewPins(DefaultPins, Pins, {});
}

void UK2Node_DCStructDeserialize::UpdateDCStructPin()
{
	DCStructPin = FindPin(PinNameHelper.DCStructName);
}

void UK2Node_DCStructDeserialize::FixupDCStructPin()
{
	TArray<UEdGraphPin*> OldPin{DCStructPin};
	RewireOldPinsToNewPins(OldPin, Pins, {});
}

void UK2Node_DCStructDeserialize::AllocateDefaultPins()
{
	DefaultPinsNames.Empty();
	
	auto ExecPin = CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Exec, UEdGraphSchema_K2::PN_Execute);
	DefaultPinsNames.Emplace(ExecPin->PinName.ToString());
	
	auto ThenPin = CreatePin(EGPD_Output, UEdGraphSchema_K2::PC_Exec, UEdGraphSchema_K2::PN_Then);
	DefaultPinsNames.Emplace(ThenPin->PinName.ToString());
	
	auto WrapperPin = CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Class, UDCWrapper_GraphWeaver::StaticClass(), *PinNameHelper.WrapperName);
	WrapperPin->DefaultObject = UDCWrapperForDefaultStruct_GraphWeaver::StaticClass();
	WrapperPin->bNotConnectable = true;
	DefaultPinsNames.Emplace(WrapperPin->PinName.ToString());

	auto ViewPin = CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Object, UGraphView::StaticClass(), *PinNameHelper.ViewName);
	DefaultPinsNames.Emplace(ViewPin->PinName.ToString());
}

void UK2Node_DCStructDeserialize::PostPlacedNewNode()
{
	BuildDCStructArrayPinByWrapperPin();
}

void UK2Node_DCStructDeserialize::PinDefaultValueChanged(UEdGraphPin* Pin)
{
	if (Pin->PinName == PinNameHelper.WrapperName)
	{
		Modify();
		UpdateDefaultPins();
		Pins.Reset();
		ErrorMsg.Reset();
		AllocateDefaultPins();
		FixupDefaultPins();
		BuildDCStructArrayPinByWrapperPin();
		GetGraph()->NotifyNodeChanged(this);
		return ;
	}
}

void UK2Node_DCStructDeserialize::ReconstructNode()
{
	UpdateDefaultPins();
	UpdateDCStructPin();
	Pins.Reset();
	AllocateDefaultPins();
	FixupDefaultPins();
	BuildDCStructArrayPinByWrapperPin();
	FixupDCStructPin();
	GetGraph()->NotifyNodeChanged(this);
}

void UK2Node_DCStructDeserialize::ExpandNode(class FKismetCompilerContext& CompilerContext, UEdGraph* SourceGraph)
{
	if (FindPinChecked(PinNameHelper.WrapperName)->DefaultObject == nullptr)[[unlikely]]
	{
		Error:
		UK2Node_CallFunction* Non = CompilerContext.SpawnIntermediateNode<UK2Node_CallFunction>(this, SourceGraph);
		Non->FunctionReference.SetExternalMember(GET_FUNCTION_NAME_CHECKED(UFunctionForUK2Node, NonFunction), UFunctionForUK2Node::StaticClass());
		Non->AllocateDefaultPins();

		CompilerContext.MovePinLinksToIntermediate(*GetExecPin(), *Non->GetExecPin());
		CompilerContext.MovePinLinksToIntermediate(*GetThenPin(), *Non->GetThenPin());

		BreakAllNodeLinks();
		return ;
	}
	UClass* WrapperType = static_cast<UClass*>(FindPinChecked(PinNameHelper.WrapperName)->DefaultObject);
	auto FunctionToCall = "ResetPerNode_" + UFunctionForUK2Node::GetClassCPPNameFromDefaultObject(WrapperType->GetDefaultObjectName().ToString());

	FString ViewName, DCStructArrayName;
	UFunction* Function = WrapperType->FindFunctionByName(*FunctionToCall);

	if (Function == nullptr)[[unlikely]]
	{
		UE_LOG(LogTemp, Error, TEXT("Function '%s' not found."), *FunctionToCall);
		goto Error;
	}
	uint8 FindView = 0, FindDCArray = 0;//只寻找第一个匹配项
	for (TFieldIterator<FProperty> It(Function) ; It ; ++It)
	{
		FProperty* Property = *It;
		if (Property->HasAnyPropertyFlags(CPF_ReturnParm))
		{
			continue ;
		}
		if (FindView == 1 && FindDCArray == 1)
			break ;
		if (FindView == 0)
		{
			if (FObjectPropertyBase* ObjectProp = CastField<FObjectPropertyBase>(Property))
			{
				if (ObjectProp->PropertyClass && ObjectProp->PropertyClass->IsChildOf(UGraphView::StaticClass()))
				{
					// 这是一个 UGraphView* 或 UGraphView 子类的指针(TObjectPtr)
					ViewName = Property->GetName();
					FindView = 1;
					continue ;
				}
			}
		}
		if (FindDCArray == 0)
		{
			if (FArrayProperty* ArrayProp = CastField<FArrayProperty>(Property))
			{
				// 获取数组内部元素类型
				FProperty* InnerProp = ArrayProp->Inner;
        
				// 检查元素是否是结构体
				if (FStructProperty* StructProp = CastField<FStructProperty>(InnerProp))
				{
					UScriptStruct* Struct = StructProp->Struct;
            
					// 检查是否是 FDCStruct_GraphWeaver 或其子结构体
					if (Struct && Struct->IsChildOf(FDCStruct_GraphWeaver::StaticStruct()))
					{
						DCStructArrayName = *Property->GetName();
						FindDCArray = 1;
						continue ;
					}
				}
			}
		}
	}

	if (ViewName.IsEmpty() || DCStructArrayName.IsEmpty())
	{
		UE_LOG(LogTemp, Error, TEXT("Function '%s' is missing a required parameter. "
			"Expected either a UGraphView-derived UObject pointer, or a TArray of structs derived from FDCStruct_GraphWeaver."), 
			*FunctionToCall);
		goto Error;
	}
	
	UK2Node_CallFunction* ResetPerNode = CompilerContext.SpawnIntermediateNode<UK2Node_CallFunction>(this, SourceGraph);
	ResetPerNode->FunctionReference.SetExternalMember(*FunctionToCall, WrapperType);
	ResetPerNode->AllocateDefaultPins();

	if (ResetPerNode->FindPin(DCStructArrayName)->Direction != EGPD_Input)
	{
		UE_LOG(LogTemp, Error, TEXT("Parameter '%s' of function '%s' is missing the 'const' or 'UPARAM(ref)' specifier."),
			*DCStructArrayName, *FunctionToCall);
		goto Error;
	}

	CompilerContext.MovePinLinksToIntermediate(*GetExecPin(), *ResetPerNode->GetExecPin());
	CompilerContext.MovePinLinksToIntermediate(*GetThenPin(), *ResetPerNode->GetThenPin());
	CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(PinNameHelper.ViewName), *ResetPerNode->FindPinChecked(ViewName));
	CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(PinNameHelper.DCStructName),
		*ResetPerNode->FindPinChecked(DCStructArrayName));
	BreakAllNodeLinks();
}

void UK2Node_DCStructDeserialize::GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const
{
	UClass* ActionKey = GetClass();
	if (ActionRegistrar.IsOpenForRegistration(ActionKey))
	{
		UBlueprintNodeSpawner* NodeSpawner = UBlueprintNodeSpawner::Create(ActionKey);
		check(NodeSpawner != nullptr);
		ActionRegistrar.AddBlueprintAction(ActionKey, NodeSpawner);
	}
}

FText UK2Node_DCStructDeserialize::GetMenuCategory() const
{
	return NSLOCTEXT("PreGraphKN", "MenuCategory", "GraphWeaver");
}

FText UK2Node_DCStructDeserialize::GetNodeTitle(ENodeTitleType::Type TitleType) const
{
	return NSLOCTEXT("PreGraphNodeKN", "NodeTitleKey", "DCStructDeserialize");
}

FSlateIcon UK2Node_DCStructDeserialize::GetIconAndTint(FLinearColor& OutColor) const
{
	static FSlateIcon Icon(FAppStyle::GetAppStyleSetName(), "GraphEditor.Default_16x");
	return Icon;
}

FText UK2Node_DCStructDeserialize::GetTooltipText() const
{
	return NSLOCTEXT("PreDCStructDeserializeKN", "GetTooltipText", "Deserialize each 'NodeInfo' based on the stored data. \n "
		"Note that before using the node, you must first call GraphView::ResetBasicInformFromBasicDC to initialize the "
		"'GraphView' information.");
}


#undef LLOCTEXT_NAMESPACE

//////////////////////////////////////////////////////////////////////////////////////////
#define LOCTEXT_NAMESPACE "FunctionsForGraphWeaver"

void UK2Node_ValidateRankingConsistency::AllocateDefaultPins()
{
	CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Object, UGraphView::StaticClass(), TEXT("GraphView"));
	
	FCreatePinParams PinParams;
	PinParams.ContainerType = EPinContainerType::Array;
	CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Int, TEXT("IgnoredNodeIndices"), PinParams);

	CreatePin(EGPD_Output, UEdGraphSchema_K2::PC_Boolean, TEXT("Consistency"));
}

void UK2Node_ValidateRankingConsistency::ExpandNode(class FKismetCompilerContext& CompilerContext,
	UEdGraph* SourceGraph)
{
	Super::ExpandNode(CompilerContext, SourceGraph);

	UK2Node_CallFunction* CallCheckFunc = CompilerContext.SpawnIntermediateNode<UK2Node_CallFunction>(this, SourceGraph);
	CallCheckFunc->FunctionReference.SetExternalMember(GET_FUNCTION_NAME_CHECKED(UGraphView, ValidateRankingConsistency_Inner), UGraphView::StaticClass());
	CallCheckFunc->AllocateDefaultPins();

	CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(TEXT("GraphView")), *CallCheckFunc->FindPinChecked(TEXT("GraphView")));
	CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(TEXT("Consistency")), *CallCheckFunc->GetReturnValuePin());

	if (FindPinChecked(TEXT("IgnoredNodeIndices"))->LinkedTo.Num() > 0)
		CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(TEXT("IgnoredNodeIndices")),
			*CallCheckFunc->FindPinChecked(TEXT("IgnoredNodeIndices")));
	else
	{
		UK2Node_CallFunction* GetEmptyIntArray = CompilerContext.SpawnIntermediateNode<UK2Node_CallFunction>(this, SourceGraph);
		GetEmptyIntArray->FunctionReference.SetExternalMember(GET_FUNCTION_NAME_CHECKED(UFunctionForUK2Node, GetEmptyIntArray),
			UFunctionForUK2Node::StaticClass());
		GetEmptyIntArray->AllocateDefaultPins();

		GetEmptyIntArray->GetReturnValuePin()->MakeLinkTo(CallCheckFunc->FindPinChecked(TEXT("IgnoredNodeIndices")));
	}

	BreakAllNodeLinks();
}

FText UK2Node_ValidateRankingConsistency::GetTooltipText() const
{
	return NSLOCTEXT("PreGraphNodeKN", "GetTooltipText_CHeckRanking", "Check whether the 'Ranking' of each element in 'RealNodes' is correct within the family \n "
	"relationships. Manually deleting certain elements from 'RealNodes' (not recommended) or calling \n "
	"the 'RemoveNodes' function may cause incorrect 'Ranking'. See the 'RemoveNodes' function for details.");
}

FText UK2Node_ValidateRankingConsistency::GetNodeTitle(ENodeTitleType::Type TitleType) const
{
	return NSLOCTEXT("UK2NodeName", "CheckIndexIsRightName", "ValidateRankingConsistency");
}

FText UK2Node_ValidateRankingConsistency::GetMenuCategory() const
{
	return NSLOCTEXT("PreGraphKN", "MenuCategory", "GraphWeaver");
}

void UK2Node_ValidateRankingConsistency::GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const
{
	UClass* ActionKey = GetClass();
	if (ActionRegistrar.IsOpenForRegistration(ActionKey))
	{
		UBlueprintNodeSpawner* NodeSpawner = UBlueprintNodeSpawner::Create(ActionKey);
		check(NodeSpawner != nullptr);
		ActionRegistrar.AddBlueprintAction(ActionKey, NodeSpawner);
	}
}



void UK2Node_ValidateRankingConsistencyLight::AllocateDefaultPins()
{
	CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Object, UGraphView::StaticClass(), TEXT("GraphView"));
	
	FCreatePinParams PinParams;
	PinParams.ContainerType = EPinContainerType::Array;
	CreatePin(EGPD_Input, UEdGraphSchema_K2::PC_Int, TEXT("IgnoredNodeIndices"), PinParams);

	CreatePin(EGPD_Output, UEdGraphSchema_K2::PC_Boolean, TEXT("Consistency"));
}

void UK2Node_ValidateRankingConsistencyLight::ExpandNode(class FKismetCompilerContext& CompilerContext,
                                                         UEdGraph* SourceGraph)
{
	Super::ExpandNode(CompilerContext, SourceGraph);

	UK2Node_CallFunction* CallCheckFunc = CompilerContext.SpawnIntermediateNode<UK2Node_CallFunction>(this, SourceGraph);
	CallCheckFunc->FunctionReference.SetExternalMember(GET_FUNCTION_NAME_CHECKED(UGraphView, ValidateRankingConsistencyLight_Inner), UGraphView::StaticClass());
	CallCheckFunc->AllocateDefaultPins();

	CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(TEXT("GraphView")), *CallCheckFunc->FindPinChecked(TEXT("GraphView")));
	CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(TEXT("Consistency")), *CallCheckFunc->GetReturnValuePin());

	if (FindPinChecked(TEXT("IgnoredNodeIndices"))->LinkedTo.Num() > 0)
		CompilerContext.MovePinLinksToIntermediate(*FindPinChecked(TEXT("IgnoredNodeIndices")),
			*CallCheckFunc->FindPinChecked(TEXT("IgnoredNodeIndices")));
	else
	{
		UK2Node_CallFunction* GetEmptyIntArray = CompilerContext.SpawnIntermediateNode<UK2Node_CallFunction>(this, SourceGraph);
		GetEmptyIntArray->FunctionReference.SetExternalMember(GET_FUNCTION_NAME_CHECKED(UFunctionForUK2Node, GetEmptyIntArray),
			UFunctionForUK2Node::StaticClass());
		GetEmptyIntArray->AllocateDefaultPins();

		GetEmptyIntArray->GetReturnValuePin()->MakeLinkTo(CallCheckFunc->FindPinChecked(TEXT("IgnoredNodeIndices")));
	}

	BreakAllNodeLinks();
}

FText UK2Node_ValidateRankingConsistencyLight::GetTooltipText() const
{
	return NSLOCTEXT("PreGraphNodeKN", "GetTooltipText_CHeckRanking", "Check whether the 'Ranking' of each element in 'RealNodes' is correct within the family \n "
	"relationships. Manually deleting certain elements from 'RealNodes' (not recommended) or calling \n "
	"the 'RemoveNodes' function may cause incorrect 'Ranking'. See the 'RemoveNodes' function for details.\n "
	"This function does not print logs. If you only want to check whether the 'Ranking' is entirely correct, this function is more suitable than \n "
	"'ValidateRankingConsistency'.");
}

FText UK2Node_ValidateRankingConsistencyLight::GetNodeTitle(ENodeTitleType::Type TitleType) const
{
	return NSLOCTEXT("UK2NodeName", "CheckIndexIsRightLightName", "ValidateRankingConsistencyLight");
}

FText UK2Node_ValidateRankingConsistencyLight::GetMenuCategory() const
{
	return NSLOCTEXT("PreGraphKN", "MenuCategory", "GraphWeaver");
}

void UK2Node_ValidateRankingConsistencyLight::GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const
{
	UClass* ActionKey = GetClass();
	if (ActionRegistrar.IsOpenForRegistration(ActionKey))
	{
		UBlueprintNodeSpawner* NodeSpawner = UBlueprintNodeSpawner::Create(ActionKey);
		check(NodeSpawner != nullptr);
		ActionRegistrar.AddBlueprintAction(ActionKey, NodeSpawner);
	}
}

#undef LOCTEXT_NAMESPACE












/*
* BlueprintExceptionInfo ExceptionInfo(EBlueprintExceptionType::AbortExecution,
			INVTEXT("execMakeCustomDataEffectData 必须使用Struct类型进行链接")
		);

		FBlueprintCoreDelegates::ThrowScriptException(P_THIS, Stack, ExceptionInfo);
ContainerPtrToValuePtr
*/

//以下是写这款插件的时候借鉴学习的源代码
//UK2Node_GetDataTableRow
//UK2Node_SpawnActorFromClass
//UK2Node_IfThenElse
//PostReconstructNode
//UK2Node_ConstructObjectFromClass
//SpawnActor()
//FCriticalSection
//UK2Node::ReallocatePinsDuringReconstruction
//UEdGraphNode::PostLoadSubobjects()
//UK2Node_Select
//UK2Node_MakeStruct
//UObject::PostEditChangeProperty
//UEdGraphNode::ValidateNodeDuringCompilation
//UK2Node_GenericCreateObject

//UEdGraphNode::PostPasteNode
//UK2Node::DoPinsMatchForReconstruction
//UK2Node::GetNodeRefreshPriority
//UEdGraphNode::PinTypeChanged
//UK2Node::ReconstructNode()
//UEdGraphSchema_K2::SplitPin()
//UK2Node_Variable
//struct FMemberReference
//CompileClassLayout
//UK2Node_GetArrayItem