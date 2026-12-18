#pragma once
#include "ecs_reflection.h"

struct PlayerStartComponent
{
    K_COMPONENT(PlayerStart)
};

K_ENTITY(Point, Name = "PlayerStartEntity", Bases = "Targetname, Angles", Color = "0 255 0", Size = "-14 -14 -50, 14 14 50",
    Description = "Player spawn. The box is the player volume; the player's eyes start at its centre.", Components = "PlayerStart")
