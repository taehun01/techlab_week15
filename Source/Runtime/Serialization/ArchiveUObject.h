#pragma once

#include "Archive.h"

// UObject 참조를 다루는 아카이브의 공통 부모. (복제용 DuplicateDataReader/Writer가 상속한다)
class FArchiveUObject : public FArchive
{
public:
	using FArchive::operator<<;
};
