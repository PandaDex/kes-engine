#pragma once
#include "entity.h"

K_ENTITY(Point, Bases = "Targetname, Angles", Color = "0 255 0", Size = "-14 -14 -50, 14 14 50",
    Description = "Player spawn. The box is the player volume; the player's eyes start at its centre.")
class PlayerStartEntity : public Entity
{
public:
    PlayerStartEntity() = default;
    ~PlayerStartEntity() override = default;
};
