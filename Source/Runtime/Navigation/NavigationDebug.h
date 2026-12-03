#pragma once

#include "Math/Vector.h"

class UWorld;
class FLineBatcher;
class FTriangleBatcher;

class FNavigationDebug
{
public:
	static void DrawNavMeshSurface(UWorld* World, FTriangleBatcher* TriangleBatcher);
	static void DrawNavMeshLines(UWorld* World, FLineBatcher* LineBatcher);
};
