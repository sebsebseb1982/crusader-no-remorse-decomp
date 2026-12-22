#pragma once
// Realistic reach (port addition, GameConfig::realistic_reach, off
// by default; issue #64). The original's item selection (item_selection.hpp)
// only looks at the distance: a switch, a computer or a chest behind a wall
// or a window can be used from the other side. With the option, the player
// must also have a clear way to the item.
//
// The way is clear when one straight line at least, from the middle of the
// player at the height of his hands or of his eyes, meets the item before any
// solid one: a wall, a closed door, a window, a force field, a floor. A crate,
// a desk or a railing lower than his eyes does not stop him; nor do people.
//
// The maps rely on the original's rule here and there: a door's switch on the
// hidden side of the wall nearest to the camera, a panel between two walls, a
// medikit under the floor. Those stay usable as in the original
// (usable_through_walls), so that the option never stops a mission.

#include "engine/world/world.hpp"

namespace crusader {

// Whether `who` has a clear way to `item`, whatever the distance.
bool within_reach(const World& world, ObjId who, ObjId item);
// The same from a place where a body of `who`'s shape would stand.
bool within_reach(const World& world, ObjId who, const World::Point& feet, ObjId item);

// Whether the original's rule still applies to `item`: `who` could stand
// nowhere around it with a clear way to it, or only where the player never
// gets (reach_places.inc).
bool usable_through_walls(const World& world, ObjId who, ObjId item);

}  // namespace crusader
