#include "ent_logic.h"
#include "entity_world.h"
#include "game_context.h"
#include "text_parse_utils.h"

bool LogicRelayComponent::ApplyKey(std::string_view key, const std::string& value)
{
    (void)key;
    enabled = !textparse::ParseBool(value, !enabled);
    return true;
}

void LogicRelayComponent::InputTrigger(const EntityInput& input)
{
    if (enabled && input.game && input.game->entities)
        input.game->entities->FireOutput(input.self, "OnTrigger", input.activator, input.value);
}

void LogicAutoComponent::OnSpawn(const EntityContext& context)
{
    if (context.game && context.game->entities)
        context.game->entities->FireOutput(context.self, "OnMapSpawn");
}
