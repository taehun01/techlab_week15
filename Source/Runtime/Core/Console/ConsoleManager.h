#pragma once

#include "Core/Types.h"
#include "Core/EngineString.h"
#include "Containers/Array.h"

#include <charconv>
#include <functional>

// 콘솔 명령 레지스트리 (UE의 IConsoleManager / FConsoleManager에 해당).
// 명령은 그 기능을 가진 런타임 코드가 등록하고, 출력 로그 같은 UI는 입력을 넘겨 실행만 한다.
// 그래서 같은 명령을 에디터와 게임 빌드가 함께 쓸 수 있다.

// 인자 목록(Args[0] = 명령 이름)과 원문 한 줄을 받는다. 인자가 잘못됐으면 false를 돌려 사용법을 출력하게 한다.
using FConsoleCommandDelegate = std::function<bool(const TArray<FString>& Args, const FString& Line)>;

struct FConsoleCommandInfo
{
	FString Name;
	FString Usage; // 예: "r.GPUSkinning [0|1]"
	FString Help;  // 자동완성 목록에 보일 한 줄 설명
	FConsoleCommandDelegate Handler;
	bool bIsVariable = false; // 값 하나를 켜고 끄는 변수형 명령(UE의 CVar)인지
};

class FConsoleManager
{
public:
	static FConsoleManager& Get();

	// 같은 이름(대소문자 무시)이 이미 있으면 덮어쓴다.
	void RegisterConsoleCommand(FConsoleCommandInfo Info);
	void UnregisterConsoleCommand(const FString& Name);

	// 한 줄을 실행한다. 모르는 명령이면 false. 사용법 안내와 "Unknown command" 로그는 여기서 남긴다.
	bool ProcessConsoleInput(const FString& Line);

	const FConsoleCommandInfo* FindCommand(const FString& Name) const;
	const TArray<FConsoleCommandInfo>& GetCommands() const { return Commands; }

private:
	FConsoleManager() = default;
	TArray<FConsoleCommandInfo> Commands;
};

// 정적 객체로 두면 프로그램 시작 시 등록되고 종료 시 해제된다 (UE의 FAutoConsoleCommand).
// 주의: 엔진은 정적 라이브러리라서, 링커가 다른 곳에서 참조하지 않는 .cpp는 통째로 버린다.
// 해당 시스템이 이미 쓰이는 .cpp(컴포넌트, 렌더러 등)에 둬야 등록이 빠지지 않는다.
class FAutoConsoleCommand
{
public:
	FAutoConsoleCommand(const char* Name, const char* Usage, const char* Help, FConsoleCommandDelegate Handler, bool bIsVariable = false);
	~FAutoConsoleCommand();
	FAutoConsoleCommand(const FAutoConsoleCommand&) = delete;
	FAutoConsoleCommand& operator=(const FAutoConsoleCommand&) = delete;

private:
	FString Name;
};

namespace ConsoleUtils
{
	TArray<FString> Tokenize(const FString& Line);

	// 콘솔 입력은 대소문자를 가리지 않는다. "stat fps"와 "STAT FPS"가 같아야 한다.
	bool EqualsIgnoreCase(const FString& A, const char* B);

	// "cmd"는 현재 값을 뒤집고, "cmd 0|1"은 그 값으로 정한다.
	bool ParseToggle(const TArray<FString>& Args, bool bCurrent, bool& bOut);

	template <typename T>
	bool ParseNumber(const FString& Text, T& Out)
	{
		const auto [End, Error] = std::from_chars(Text.data(), Text.data() + Text.size(), Out);
		return Error == std::errc{} && End == Text.data() + Text.size();
	}

	// [0|1] 토글 하나를 정적 bool에 묶는 변수형 명령을 만든다. Apply가 있으면 값을 직접 쓰는 대신 호출한다.
	FConsoleCommandDelegate MakeBoolToggle(const char* Name, bool& Value, std::function<void(bool)> Apply = nullptr);
}
