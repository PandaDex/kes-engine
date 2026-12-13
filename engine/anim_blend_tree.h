#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "animation_clip.h"

struct KModelData;
using AnimBlendTreeHandle = uint32_t;

enum class AnimPortType
{
    Pose,
    Float,
    Int,
    Bool
};

enum class AnimParamKind
{
    Float,
    Int,
    Bool,
    Enum,
    Name,
    Clip,
    Bone
};

struct AnimNodePortInfo
{
    std::string name;
    AnimPortType type = AnimPortType::Float;
    float defaultValue = 0.0f;
};

struct AnimNodeParamInfo
{
    std::string name;
    AnimParamKind kind = AnimParamKind::Float;
    std::string defaultValue;
    std::vector<std::string> options;
};

struct AnimNodeInfo
{
    std::string type;
    std::string title;
    std::string category;
    std::string description;
    std::vector<AnimNodePortInfo> inputs;
    std::vector<AnimNodePortInfo> outputs;
    std::vector<AnimNodeParamInfo> params;

    int InputIndex(const std::string& name) const;
    int OutputIndex(const std::string& name) const;
    const AnimNodeParamInfo* Param(const std::string& name) const;
};

const std::vector<AnimNodeInfo>& GetAnimNodeCatalog();
const AnimNodeInfo* FindAnimNodeInfo(const std::string& type);

struct AnimBlendTreeNode
{
    int32_t id = 0;
    // Id of the state whose graph holds the node; 0 is the top-level graph.
    int32_t graph = 0;
    std::string type;
    float position[2] = { 0.0f, 0.0f };
    std::vector<std::pair<std::string, std::string>> values;

    const std::string* Find(const std::string& key) const;
    void Set(const std::string& key, const std::string& value);
};

struct AnimBlendTreeLink
{
    int32_t fromNode = 0;
    std::string fromPort;
    int32_t toNode = 0;
    std::string toPort;
};

enum class AnimConditionOp
{
    IsTrue,
    IsFalse,
    Greater,
    Less,
    GreaterEqual,
    LessEqual,
    Equal,
    NotEqual,
    Triggered
};

const char* AnimConditionOpName(AnimConditionOp op);
bool ParseAnimConditionOp(const std::string& name, AnimConditionOp& outOp);

struct AnimTransitionCondition
{
    std::string parameter;
    AnimConditionOp op = AnimConditionOp::IsTrue;
    float value = 0.0f;
};

struct AnimBlendTreeState
{
    int32_t id = 0;
    int32_t machine = 0;
    std::string name;
    float position[2] = { 0.0f, 0.0f };
    bool entry = false;
};

// One transition per frame, in file order. No conditions and no exit time never fires.
struct AnimBlendTreeTransition
{
    static constexpr int32_t AnyState = -1;

    int32_t machine = 0;
    int32_t from = AnyState;
    int32_t to = 0;
    float duration = 0.2f;
    float exitTime = -1.0f;
    std::vector<AnimTransitionCondition> conditions;
};

struct AnimBlendTreeData
{
    std::string name;
    std::string modelPath;
    std::vector<AnimBlendTreeNode> nodes;
    std::vector<AnimBlendTreeLink> links;
    std::vector<AnimBlendTreeState> states;
    std::vector<AnimBlendTreeTransition> transitions;
};

bool IsAnimBlendTreePath(const std::string& path);
bool LoadAnimBlendTreeFile(const char* path, AnimBlendTreeData& outTree, std::string* outError = nullptr);
bool SaveAnimBlendTreeFile(const char* path, const AnimBlendTreeData& tree, std::string* outError = nullptr);

struct AnimBlendTreeParameter
{
    std::string name;
    AnimPortType type = AnimPortType::Float;
    float defaultValue = 0.0f;
    // Bool that stays set until a transition using it fires.
    bool trigger = false;
};

struct AnimRagdollSettings
{
    float coneAngle = 0.0f;
    float twistAngle = 0.0f;
    float damping = 0.0f;
    const std::vector<AnimationTransform>* startPose = nullptr;
};

class AnimBlendTreeInstance
{
public:
    using ClipResolver = std::function<const AnimationClipData*(const std::string& path)>;

    bool Build(const AnimBlendTreeData& tree, std::string* outError = nullptr);
    bool IsBuilt() const { return outputNode >= 0; }
    void Reset();

    const std::vector<AnimBlendTreeParameter>& Parameters() const { return parameters; }
    void SetFloat(const std::string& name, float value);
    void SetBool(const std::string& name, bool value);
    void SetInt(const std::string& name, int value);
    void SetTrigger(const std::string& name);
    float GetValue(const std::string& name) const;

    bool Evaluate(const KModelData& model, float dt, const ClipResolver& clips, std::vector<AnimationTransform>& outPose);

    // Ragdoll nodes output this pose while it is set, and their input until then.
    void SetRagdollPose(const std::vector<AnimationTransform>* pose) { ragdollPose = pose; }
    // True when a Ragdoll node fed the output in the last Evaluate.
    bool GetActiveRagdoll(AnimRagdollSettings& outSettings) const;

    float GetNodeTime(int32_t nodeId) const;
    float GetNodeWeight(int32_t nodeId) const;
    float GetStateWeight(int32_t stateId) const;
    int32_t GetActiveState(int32_t machineNodeId) const;

private:
    enum class Kind;
    struct Condition
    {
        std::string parameter;
        AnimConditionOp op = AnimConditionOp::IsTrue;
        float value = 0.0f;
    };
    struct Transition
    {
        int32_t from = -1;
        int32_t to = 0;
        float duration = 0.0f;
        float exitTime = -1.0f;
        std::vector<Condition> conditions;
    };
    struct State
    {
        int32_t id = 0;
        int32_t output = -1;
        std::vector<int32_t> nodes;
        float progress = 0.0f;
        float weight = 0.0f;
    };
    struct Machine
    {
        int32_t node = -1;
        int32_t entry = 0;
        std::vector<State> states;
        std::vector<Transition> transitions;

        int32_t current = -1;
        int32_t previous = -1;
        float fade = 1.0f;
        float duration = 0.0f;
        bool frozen = false;
        std::vector<AnimationTransform> frozenPose;
    };
    struct Input
    {
        int32_t node = -1;
        int32_t port = 0;
        float value = 0.0f;
    };
    struct Node
    {
        int32_t id = 0;
        Kind kind = {};
        std::vector<Input> inputs;
        float params[4] = {};
        int op = 0;
        bool flag = false;
        std::string text;

        uint32_t stamp = 0;
        float scalar = 0.0f;
        float weight = 0.0f;
        std::vector<AnimationTransform> pose;
        float time = 0.0f;
        float progress = 0.0f;
        int32_t active = -1;
        int32_t previous = -1;
        float fade = 1.0f;
        int32_t machine = -1;
        const AnimationClipData* clip = nullptr;
        bool clipResolved = false;
        std::vector<uint8_t> mask;
        const KModelData* maskModel = nullptr;
    };

    float EvalScalar(int32_t nodeIndex, int32_t port);
    float InputScalar(const Node& node, size_t input);
    const std::vector<AnimationTransform>& InputPose(const Node& node, size_t input, float share);
    void AddWeight(int32_t nodeIndex, float weight);
    const std::vector<AnimationTransform>& EvalPose(int32_t nodeIndex, float weight);
    void EvalSelect(Node& node, int32_t target, size_t firstPose, size_t poseCount);
    void EvalMachine(Node& node);
    const std::vector<AnimationTransform>& EvalState(Machine& machine, int32_t state, float share);
    bool TransitionPasses(const Machine& machine, const Transition& transition) const;
    void EnterState(Machine& machine, const Node& node, int32_t state, float duration);
    void ResetMachine(Machine& machine);

    std::vector<Node> nodes;
    std::vector<Machine> machines;
    struct Link
    {
        int32_t from;
        int32_t to;
        float share;
    };
    std::vector<Link> links;
    std::vector<AnimBlendTreeParameter> parameters;
    std::unordered_map<std::string, float> values;
    int32_t outputNode = -1;
    uint32_t frame = 0;
    float frameDt = 0.0f;
    const KModelData* model = nullptr;
    const ClipResolver* clips = nullptr;
    std::vector<AnimationTransform> bindPose;
    const KModelData* bindPoseModel = nullptr;
    const std::vector<AnimationTransform>* ragdollPose = nullptr;
    int32_t activeRagdoll = -1;
};
