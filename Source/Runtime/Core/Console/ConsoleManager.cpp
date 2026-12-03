#include "EnginePCH.h"
#include "Core/Console/ConsoleManager.h"
#include "Core/EngineLog.h"

#include <cctype>
#include <sstream>

FConsoleManager& FConsoleManager::Get()
{
	// 함수 안 정적 객체라 다른 번역 단위의 FAutoConsoleCommand보다 먼저 만들어지고 나중에 없어진다.
	static FConsoleManager Instance;
	return Instance;
}

void FConsoleManager::RegisterConsoleCommand(FConsoleCommandInfo Info)
{
	for (FConsoleCommandInfo& Existing : Commands)
	{
		if (ConsoleUtils::EqualsIgnoreCase(Existing.Name, Info.Name.c_str()))
		{
			Existing = std::move(Info);
			return;
		}
	}
	Commands.Add(std::move(Info));
}

void FConsoleManager::UnregisterConsoleCommand(const FString& Name)
{
	for (int32 Index = 0; Index < Commands.Num(); ++Index)
	{
		if (ConsoleUtils::EqualsIgnoreCase(Commands[Index].Name, Name.c_str()))
		{
			Commands.RemoveAt(Index, 1);
			return;
		}
	}
}

const FConsoleCommandInfo* FConsoleManager::FindCommand(const FString& Name) const
{
	for (const FConsoleCommandInfo& Command : Commands)
		if (ConsoleUtils::EqualsIgnoreCase(Command.Name, Name.c_str()))
			return &Command;
	return nullptr;
}

bool FConsoleManager::ProcessConsoleInput(const FString& Line)
{
	const TArray<FString> Args = ConsoleUtils::Tokenize(Line);
	if (Args.Num() == 0)
		return false;

	const FConsoleCommandInfo* Command = FindCommand(Args[0]);
	if (!Command)
	{
		FLog::Log(ELogVerbosity::Info, "Unknown command: '{}'", Line);
		return false;
	}

	// 핸들러가 명령을 등록·해제해 배열이 바뀔 수 있으므로 복사본으로 실행한다.
	const FConsoleCommandDelegate Handler = Command->Handler;
	const FString Usage = Command->Usage;
	if (!Handler || !Handler(Args, Line))
		FLog::Log(ELogVerbosity::Info, "Usage: {}", Usage);
	return true;
}

FAutoConsoleCommand::FAutoConsoleCommand(const char* InName, const char* Usage, const char* Help, FConsoleCommandDelegate Handler, bool bIsVariable)
    : Name(InName)
{
	FConsoleManager::Get().RegisterConsoleCommand({Name, Usage ? Usage : InName, Help ? Help : "", std::move(Handler), bIsVariable});
}

FAutoConsoleCommand::~FAutoConsoleCommand()
{
	FConsoleManager::Get().UnregisterConsoleCommand(Name);
}

namespace ConsoleUtils
{
	TArray<FString> Tokenize(const FString& Line)
	{
		TArray<FString> Tokens;
		std::istringstream Stream(Line);
		for (FString Token; Stream >> Token;)
			Tokens.Add(Token);
		return Tokens;
	}

	bool EqualsIgnoreCase(const FString& A, const char* B)
	{
		if (!B)
			return false;
		size_t Index = 0;
		for (; Index < A.size() && B[Index]; ++Index)
		{
			if (std::toupper(static_cast<unsigned char>(A[Index])) != std::toupper(static_cast<unsigned char>(B[Index])))
				return false;
		}
		return Index == A.size() && B[Index] == '\0';
	}

	bool ParseToggle(const TArray<FString>& Args, bool bCurrent, bool& bOut)
	{
		if (Args.Num() == 1)
		{
			bOut = !bCurrent;
			return true;
		}
		if (Args.Num() == 2 && (Args[1] == "0" || Args[1] == "1"))
		{
			bOut = (Args[1] == "1");
			return true;
		}
		return false;
	}

	FConsoleCommandDelegate MakeBoolToggle(const char* Name, bool& Value, std::function<void(bool)> Apply)
	{
		return [Name = FString(Name), &Value, Apply = std::move(Apply)](const TArray<FString>& Args, const FString&)
		{
			bool bOn = false;
			if (!ParseToggle(Args, Value, bOn))
				return false;
			if (Apply)
				Apply(bOn);
			else
				Value = bOn;
			FLog::Log(ELogVerbosity::Info, "{} = {}", Name, bOn ? 1 : 0);
			return true;
		};
	}
}
