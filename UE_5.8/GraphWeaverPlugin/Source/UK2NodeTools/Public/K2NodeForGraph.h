// Copyright 2026 RainButterfly. All Rights Reserved.

//实际上因为涉及到使用原生c++的单例模式来进行View,Node,DCStruct的管理,而虚幻的撤销操作又不能对
//单例模式起作用,所以即使添加了Modify也不能起什么作用
//ReconstructNode里面的Modify貌似实际上不起作用

#pragma once

#include "CoreMinimal.h"
#include <coroutine>
#include "K2Node.h"
#include "Engine/TimerHandle.h"
#include <atomic>
#include <memory>
#include "EdGraph/EdGraph.h"
#include "UObject/StrongObjectPtrTemplates.h"

#if defined(__has_include)
	#if __has_include("../../../Source/GraphWeaverFive/GraphWeaverFive.h")
		#include "../../../Source/GraphWeaverFive/GraphWeaverFive.h" 
	#endif
#endif

#include "K2NodeForGraph.generated.h"

class UNodeInfoBase_GraphWeaver;
class UDCWrapper_GraphWeaver;
class UK2Node_CallFunction;
class UK2Node_SpawnGraphView;
class UK2Node_SpawnGraphNode;
struct FNamesInputNode;
class UEdGraphPin;
class UK2Node_GetDCStruct;


#define EMPTY_LOG_UK2NODE() UE_LOG(GraphWeaverLog, Error, TEXT("        "))
#define WAITING_MOD_LOG_UK2NODE() \
    do { \
        UE_LOG(GraphWeaverLog, Error, TEXT("The code here is incomplete and needs to be fixed immediately.")); \
        UE_LOG(GraphWeaverLog, Error, TEXT("File: %s, Func: %s, Line: %d"), TEXT(__FILE__), TEXT(__FUNCTION__), __LINE__); \
        EMPTY_LOG_UK2NODE() \
    } while(0)

#define USE 1
#define UNUSE 0
#define PINNAME Pin->PinName.ToString()


FString GenerateRandomString(int32 Length);

//2026.12.9 我承认想实现全自动自动链接确实
//至少对我现在来说做不到.回退到最朴素的方式吧
#if USE

class FEditorLinkerTask
{
public:
	struct promise_type
	{
		std::suspend_never initial_suspend() noexcept;
		std::suspend_never final_suspend() noexcept;
		FEditorLinkerTask get_return_object() noexcept;
		void return_void() noexcept;
		void unhandled_exception() noexcept;
	};
};


class FPollAwaiter
{
public:
	// 构造函数：超时秒数 + 监控对象（用于防止UObject被GC）
	FPollAwaiter(float InTimeout, TWeakObjectPtr<UK2Node> InOwner)
		: TimeoutSeconds(InTimeout), WeakOwner(InOwner) {}
    
	// 禁止拷贝（避免生命周期混乱）
	FPollAwaiter(const FPollAwaiter&) = delete;
	FPollAwaiter& operator=(const FPollAwaiter&) = delete;
	~FPollAwaiter() { bIsActive = false; }

public:
	double TimeoutSeconds;
	TWeakObjectPtr<UK2Node> WeakOwner;
	std::atomic<bool> bIsActive{true};

	// 所有轮询状态数据（通过shared_ptr共享）
	struct PollState
	{
		std::coroutine_handle<> Handle;
		float TimeoutSeconds;
		TWeakObjectPtr<UK2Node> WeakOwner;
		std::atomic<bool> bIsActive{true};
		float ElapsedTime = 0.0f;
		FTimerHandle TimerHandle;
	};

	static bool IsConditionMet(std::shared_ptr<PollState> State);
	// 静态轮询函数（不捕获this，避免悬挂指针）
	static void StartPolling(std::shared_ptr<PollState> State, float ElapsedTime);

	bool await_ready() noexcept;
	void await_suspend(std::coroutine_handle<> handle) noexcept;
	void await_resume() noexcept;
};

#endif


//写这个代码的时候编译器有bug不能很好支持复合表达式,只能这么写了
//这里T不能传指针
template<typename T>
concept CanRedoUndoBasic = requires (T t)
{
	t.RedoUndoNewTop;
	t.RedoUndoOldTop;
	requires std::is_same_v<int32, std::remove_cvref_t<decltype(t.RedoUndoNewTop)>>;
	requires std::is_same_v<int32, std::remove_cvref_t<decltype(t.RedoUndoOldTop)>>;
};

//不保证回撤\重做之后的节点引脚数量是否正确,只保证:
//Helper会告诉节点当前回撤\重做之后是哪一个引脚的值发生了变化
//节点自己根据发生变化的引脚值去重新构建逻辑
template<typename Outer>
class RedoUndoStackHelper
{
public:
	//用于保存外部的K2Node节点.这里不使用TStrongObjectPtr是因为在别的地方我已经保存过了.这里使用普通的避免混乱
	TObjectPtr<Outer> outer;
	template<typename T>
		requires CanRedoUndoBasic<std::remove_pointer_t<T>>
	RedoUndoStackHelper(T&& t) : outer(Forward<T>(t)){}
	
	void AddNewOperation()
	{
		++outer->RedoUndoNewTop;
	}

	bool Handle()
	{
		if (outer->RedoUndoNewTop < outer->RedoUndoOldTop)//Ctrl+Z 撤销操作
		{
			return true;
		}
		
		//刚创建节点就Ctrl+Z撤销节点,或者撤销节点后Ctrl+Y恢复节点,或者单纯移动了一下节点位置UndoRedo回之前的位置
		//或者操作人B修改了操作人A创建的某个节点
		if (outer->RedoUndoNewTop == outer->RedoUndoOldTop)
		{
			return false;
		}
		
		//Ctrl+Y 重做操作
		return true;
	}
	
	FString GetSpaceName()
	{
		return "Space";
	}
};

template<typename T>
RedoUndoStackHelper(T&&) -> RedoUndoStackHelper<std::remove_cvref_t<T>>;

//存放所有的UK2Node_SpawnGraphView.存放ExplicitName
//只存放有效的GraphView.无效的,例如马上死亡的,Copied,NameSameAsOther都不会放进来
class  AllGraphViewArray
{
public:
	
	static AllGraphViewArray& Get()
	{
		static AllGraphViewArray Instance;  // C++11保证线程安全
		return Instance;
	}

	FString GetKeyName(UK2Node_SpawnGraphView* View);
	
	void AddView(UK2Node_SpawnGraphView* View);
	
	void RemoveView(UK2Node_SpawnGraphView* View);
	
	TMap<FString, TStrongObjectPtr<UK2Node_SpawnGraphView>>& GetAllViews()
	{
		return ViewName;
	}
	
private:
	TMap<FString, TStrongObjectPtr<UK2Node_SpawnGraphView>> ViewName;//这里的指针是给SpawnGraphNode使用的!!!
};

//有一个叫DCWrapperType的节点似乎从来根本没用过
UCLASS(meta = (Keywords = "Spawn Create Graph"))
class UK2NODETOOLS_API UK2Node_SpawnGraphView : public UK2Node
{
	GENERATED_BODY()
public://此板块用于处理DoRedo这种Ctrl+Z和Ctrl+Y的操作
	//总记录
	UPROPERTY()
	int32 RedoUndoNewTop;//sure
	int32 RedoUndoOldTop;//Old不能使用UPROPERTY修饰.sure
	
	RedoUndoStackHelper<UK2Node_SpawnGraphView> RedoUndo{this};//sure

	void ResetRedoUndo();
	
;public:
	struct SpawnGraphViewPinName
	{
		FString ConstructConfig = "ConstructConfig";
		FString ReturnValue = "GraphView";
		FString GraphViewName = "GraphViewName";
		FString LinkViewName = "LinkName";
		FString WayToDealSameNode = "WayToDealSameNode";
		FString AllocateSize = "AllocateSize";
		FString RealNodesType = "RealNodesType";
		FString ConstructConfig_NamingOfRules = "NamingOfRules";
		FString ConstructConfig_Precision = "Precision";
	} PinNameHelper;

	UEdGraphPin* GetNamesConfigPin() const;
	UEdGraphPin* GetReturnValuePin() const;
	UEdGraphPin* GetViewLinkNamePin() const;
	UEdGraphPin* GetGraphViewNamePin() const;
	UEdGraphPin* GetDealSameNodePin() const;
	UEdGraphPin* GetNodeInfoTypePin() const;
	UEdGraphPin* GetAllocateSizePin() const;

public:
	FString OldGraphViewName;
	FString OldViewLinkName;
	UPROPERTY()
	int32 IndexValueOfWayToDealSameNode = 0;//sure
	TWeakObjectPtr<UNodeInfoBase_GraphWeaver> NodeInfoBase;
	int32 OldAllocateSize;
	bool ConstructConfigNamingOfRules = true;
	int32 ConstructConfigPrecision = 1;

	void CopyPinValueFromOldView();
	
	UPROPERTY()
	FGuid UserGuid;
	//UPROPERTY(EditAnywhere, Category = "GraphWeaver|UK2Node" ,
		//meta = (ToolTip = "When you create a 'SpawnGraphNode' and set 'GetGraphViewWay' to 'Link',  and then create a 'SpawnGraphView', the system must wait for the 'SpawnGraphView' to be fully loaded into the Blueprint before it can connect to the corresponding 'SpawnGraphNode'.The 'MaxWaitTime' specifies how long (in seconds) the system will wait for the View to load into the Blueprint.If this value is too large, it may cause stuttering or lag.If your computer has sufficient performance, you can reduce this value.The minimum allowed value is '0.2' seconds."))
	//double MaxWaitTime = 2.f;
	
public:
	void UpdateGraphViewName();
	void UpdateLinkNameForThisNode();

	//该函数只在PostPlacedNewNode里面进行调用,这个时候GraphView还没有写Name所以无需查找Name方式的孩子
	//FEditorLinkerTask DelayLinkChild_Link();

public:
	//virtual void PostInitProperties() override;
	virtual void PreEditUndo() override;
	virtual void PostEditUndo() override;
	
	virtual void AllocateDefaultPins() override;
	virtual void PinDefaultValueChanged(UEdGraphPin* Pin) override;
	virtual void PostPlacedNewNode() override;
	//设置UserGuid是为了可以通过删除节点的Guid检测
	virtual void PostPasteNode() override;
	virtual void ReconstructNode() override;
	virtual void DestroyNode() override;
	
	//该函数由拷贝体执行而不是本体执行。不能理解
	virtual void ValidateNodeDuringCompilation(class FCompilerResultsLog& MessageLog) const override;
	virtual void ExpandNode(class FKismetCompilerContext& CompilerContext, UEdGraph* SourceGraph) override;

	virtual void GetPinHoverText(const UEdGraphPin& Pin, FString& HoverTextOut) const override;
	virtual FText GetMenuCategory() const override;
	virtual void GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const override;
	virtual bool ShouldShowNodeProperties() const override;
	virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
	virtual FSlateIcon GetIconAndTint(FLinearColor& OutColor) const override;
	virtual FText GetTooltipText() const override;
};


UCLASS()
class UK2NODETOOLS_API UK2Node_SpawnGraphNode : public UK2Node
{
	GENERATED_BODY()
public:
	struct SpawnGraphNodePinName
	{
		FString GraphViewName = "GraphViewName";
		FString ViewLinkName = "ViewLinkName";
		FString AutoBuild = "AutoBuild";
		FString ReturnValue = "GraphNode";
		FString NamesInput = "NamesInput";
		FString NamesInput_SelfName = "SelfName";
		FString NamesInput_ParentNames = "ParentNames";
		FString NamesInput_BroNames = "BroNames";
		FString NodeName = "NodeName";
	} PinNameHelper;
	
	UEdGraphPin* GetGraphViewNamePin() const;
	UEdGraphPin* GetViewLinkNamePin() const;
	UEdGraphPin* GetNodeNamePin() const;
public:
	UPROPERTY()
	int32 RedoUndoNewTop;//sure
	int32 RedoUndoOldTop;//Old不能使用UPROPERTY修饰.sure
	
	RedoUndoStackHelper<UK2Node_SpawnGraphNode> RedoUndo{this};
	void ResetRedoUndo();
public:
	
	UPROPERTY()
	FGuid UserGuid;//sure
	
	FString OldGraphViewName;
	FString OldNamesInputSelfName;

	UPROPERTY(EditAnywhere, Category = "GraphWeaver|UK2Node", meta = (ToolTip = "Whether this 'GraphNode' should automatically participate in the construction of the 'GraphView'."))
	bool AutoBuild = true;
	
public:
	void UpdateHiddenNodeName();
public:
	void CopyPinValueFromOldView();
public:
	virtual void PreEditUndo() override;
	virtual void PostEditUndo() override;
	
	virtual void AllocateDefaultPins() override;
	virtual void PinDefaultValueChanged(UEdGraphPin* Pin) override;
	virtual void PostPlacedNewNode() override;
	virtual void PostPasteNode() override;
	virtual void ReconstructNode() override;
	virtual void DestroyNode() override;
	//virtual void PostLoad() override;
	virtual void PostEditChangeProperty(struct FPropertyChangedEvent& PropertyChangedEvent) override;
	
	virtual void ValidateNodeDuringCompilation(class FCompilerResultsLog& MessageLog) const override;
	virtual void ExpandNode(class FKismetCompilerContext& CompilerContext, UEdGraph* SourceGraph) override;
	
	virtual void GetPinHoverText(const UEdGraphPin& Pin, FString& HoverTextOut) const override;
	virtual void GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const override;
	virtual FText GetMenuCategory() const override;
	virtual bool ShouldShowNodeProperties() const override;
	virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
	virtual FSlateIcon GetIconAndTint(FLinearColor& OutColor) const override;
	virtual FText GetTooltipText() const override;
};


class AllGraphNodeArray
{
public:
	static AllGraphNodeArray& Get()
	{
		static AllGraphNodeArray Instance;
		return Instance;
	}

	TMap<FString, TStrongObjectPtr<UK2Node_SpawnGraphNode>> &GetAllNodes()
	{
		return Nodes;
	}

	void AddNode(UK2Node_SpawnGraphNode* Node)
	{
		if (!IsValid(Node))[[unlikely]]
			return;
		Nodes.Emplace(Node->GetNodeNamePin()->DefaultValue, Node);
	}

	void RemoveNode(UK2Node_SpawnGraphNode* Node)
	{
		Nodes.Find(Node->GetNodeNamePin()->DefaultValue)->Reset();
	}
	
	TMap<FString, TStrongObjectPtr<UK2Node_SpawnGraphNode>> Nodes;
};


//下面是一些辅助使用插件的节点



UCLASS()
class UK2NODETOOLS_API UK2Node_GetDCStruct : public UK2Node
{
	GENERATED_BODY()
public:
	struct StructPinName
	{
		FString GraphView = "GraphView";
		FString ReturnValue = "DCStruct";
		FString DCWrapper = "DCWrapper";
	}PinNameHelper;

	UEdGraphPin* GetReturnValuePin() const;
	UEdGraphPin* GetDCWrapperPin() const;
	TArray<UEdGraphPin*> GetOldPinsExpectReturnValuePin();
public:
	UPROPERTY()
	FGuid UserGuid;

	void BuildReturnValuePinByDCWrapperPin();
	FEditorLinkerTask WaitJoinInBlueprint();

	void BreakAllLinkedTo()
	{
		for (auto Pin : Pins)
		{
			for (auto LinkedPin : Pin->LinkedTo)
			{
				//由GetDCStruct节点进行Modify()
				LinkedPin->LinkedTo.RemoveSingle(Pin);
				LinkedPin->GetOwningNode()->PinConnectionListChanged(LinkedPin);
				LinkedPin->GetOwningNode()->GetGraph()->NotifyNodeChanged(LinkedPin->GetOwningNode());
			}
		}
	}
public:
	TWeakObjectPtr<UDCWrapper_GraphWeaver> OldDCWrapper;
	void CopyPinValueFromOldView();

public:
	virtual void AllocateDefaultPins() override;
	virtual void PinDefaultValueChanged(UEdGraphPin* Pin) override;
	virtual void PostPlacedNewNode() override;
	virtual void PostPasteNode() override;
	virtual void ReconstructNode() override;
	virtual void DestroyNode() override;

	virtual void ValidateNodeDuringCompilation(class FCompilerResultsLog& MessageLog) const override;
	//只有分身才执行这个
	//我不行了,为什么是先执行ExpandNode再执行Validate啊
	virtual void ExpandNode(class FKismetCompilerContext& CompilerContext, UEdGraph* SourceGraph) override;
	
	virtual void GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const override;
	virtual FText GetMenuCategory() const override;
	virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
	virtual FSlateIcon GetIconAndTint(FLinearColor& OutColor) const override;
	virtual FText GetTooltipText() const override;
};

UCLASS()
class UK2Node_DCStructDeserialize : public UK2Node
{
	GENERATED_BODY()
	struct PinNameHelperStruct
	{
		FString WrapperName = "DCWrapper";
		FString DCStructName = "DCStruct";
		FString ViewName = "GraphView";
	} PinNameHelper;
public:
	void BuildDCStructArrayPinByWrapperPin();
	
	UPROPERTY()
	TArray<FString> DefaultPinsNames;
	TArray<UEdGraphPin*> DefaultPins;

	TArray<UEdGraphPin*> GetDefaultPins();
	void UpdateDefaultPins();
	void FixupDefaultPins();

	UEdGraphPin* DCStructPin = nullptr;

	void UpdateDCStructPin();
	void FixupDCStructPin();
public:
	virtual void AllocateDefaultPins() override;
	virtual void PostPlacedNewNode() override;
	virtual void PinDefaultValueChanged(UEdGraphPin* Pin) override;
	virtual void ReconstructNode() override;

	virtual void ExpandNode(class FKismetCompilerContext& CompilerContext, UEdGraph* SourceGraph) override;

	virtual void GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const override;
	virtual FText GetMenuCategory() const override;
	virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
	virtual FSlateIcon GetIconAndTint(FLinearColor& OutColor) const override;
	virtual FText GetTooltipText() const override;
};











/////////////////////////////////////////////

//检查Ranking是否合理
UCLASS()
class UK2Node_ValidateRankingConsistency : public UK2Node
{
	GENERATED_BODY()

public:
	virtual void AllocateDefaultPins() override;

	virtual void ExpandNode(class FKismetCompilerContext& CompilerContext, UEdGraph* SourceGraph) override;

	virtual FText GetTooltipText() const override;
	virtual bool IsNodePure() const override{return true;}
	virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
	virtual FText GetMenuCategory() const override;
	virtual void GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const override;
};


//快速检查Ranking是否完全正确,不进行日志打印
UCLASS()
class UK2Node_ValidateRankingConsistencyLight : public UK2Node
{
	GENERATED_BODY()

public:
	virtual void AllocateDefaultPins() override;

	virtual void ExpandNode(class FKismetCompilerContext& CompilerContext, UEdGraph* SourceGraph) override;

	virtual FText GetTooltipText() const override;
	virtual bool IsNodePure() const override{return true;}
	virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
	virtual FText GetMenuCategory() const override;
	virtual void GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const override;
};


//创建一个辅助类用来收集哪些类可以被当作SpawnGraphView的孩子.后续尝试通过反射来优化代码结构.
//注意,该辅助类只属于实验产品.稍后进行完善
UCLASS(HideDropdown)
class UCollectSonOfGraphViw : public UObject
{
	GENERATED_BODY()
public:
	
};











/*
*/










