// Copyright (c) 2021 LocalizeDirect AB

#include "GridlyTask_DownloadLocalizedTexts.h"

#include "Engine/EngineTypes.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "Gridly.h"
#include "GridlyGameSettings.h"
#include "GridlyLocalizedTextConverter.h"
#include "GridlyTableRow.h"
#include "HttpModule.h"
#include "JsonObjectConverter.h"
#include "GenericPlatform/GenericPlatformHttp.h"
#include "Runtime/Online/HTTP/Public/Interfaces/IHttpResponse.h"

UGridlyTask_DownloadLocalizedTexts::UGridlyTask_DownloadLocalizedTexts()
{
	if (!HasAnyFlags(RF_ClassDefaultObject))
	{
		AddToRoot();
	}
}

void UGridlyTask_DownloadLocalizedTexts::Activate()
{
	const UGridlyGameSettings* GameSettings = GetMutableDefault<UGridlyGameSettings>();
	const FGridlyConnection Connection = GameSettings->ResolveConnectionForTarget(TargetName);

	Limit = FMath::Max(1, static_cast<int>(Connection.ImportMaxRecordsPerRequest));
	TotalCount = 0;
	ReceivedCount = 0;

	ViewIds.Reset();
	for (const FString& ViewId : Connection.ImportFromViewIds)
	{
		if (!ViewId.IsEmpty())
		{
			ViewIds.Add(ViewId);
		}
	}

	UE_LOG(LogGridly, Log, TEXT("DownloadLocalizedTexts activating for target '%s' with %d view ID(s)"),
		TargetName.IsEmpty() ? TEXT("<global>") : *TargetName, ViewIds.Num());

	PolyglotTextDatas.Reset();
	PolyglotTextDataIndexByKey.Reset();

	RequestPage(0, 0);
}

void UGridlyTask_DownloadLocalizedTexts::RequestPage(const int ViewIdIndex, const int Offset)
{
	CurrentViewIdIndex = ViewIdIndex;
	CurrentOffset = Offset;

	if (ViewIds.Num() == 0)
	{
		const FGridlyResult FailResult = FGridlyResult{"Unable to import texts: no view IDs were specified"};
		UE_LOG(LogGridly, Error, TEXT("%s"), *FailResult.Message);
		OnFail.Broadcast(PolyglotTextDatas, 1.f, FailResult);
		if (OnFailDelegate.IsBound())
			OnFailDelegate.Execute(PolyglotTextDatas, FailResult);
		return;
	}

	if (ViewIdIndex < ViewIds.Num())
	{
		const FString& ViewId = ViewIds[ViewIdIndex];

		const UGridlyGameSettings* GameSettings = GetMutableDefault<UGridlyGameSettings>();
		const FGridlyConnection Connection = GameSettings->ResolveConnectionForTarget(TargetName);
		const FString ApiKey = Connection.ImportApiKey;

		const FString PaginationSettings =
			FGenericPlatformHttp::UrlEncode(FString::Printf(TEXT("{\"offset\":%d,\"limit\":%d}"), Offset, Limit));

		FStringFormatNamedArguments Args;
		Args.Add(TEXT("ViewId"), *ViewId);
		Args.Add(TEXT("PaginationSettings"), *PaginationSettings);
		const FString Url = FString::Format(TEXT("https://api.gridly.com/v1/views/{ViewId}/records?page={PaginationSettings}"),
			Args);

		HttpRequest = FHttpModule::Get().CreateRequest();
		HttpRequest->SetHeader(TEXT("Accept"), TEXT("application/json"));
		HttpRequest->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
		HttpRequest->SetHeader(TEXT("Authorization"), FString::Printf(TEXT("ApiKey %s"), *ApiKey));

		HttpRequest->SetVerb(TEXT("GET"));
		HttpRequest->SetURL(Url);

		HttpRequest->OnProcessRequestComplete().BindUObject(this, &UGridlyTask_DownloadLocalizedTexts::OnProcessRequestComplete);

		OnProgress.Broadcast(PolyglotTextDatas, .1f, FGridlyResult::Success);
		if (OnProgressDelegate.IsBound())
			OnProgressDelegate.Execute(PolyglotTextDatas, .1f);

		// Throttles number of requests by sleeping between each

		UWorld* World = nullptr;
		if (IsValid(WorldContextObject))
		{
			World = WorldContextObject->GetWorld();
		}
		if (World && IsValid(World))
		{
			FTimerHandle TimerHandle;
			World->GetTimerManager().SetTimer(TimerHandle, [this, ViewId, Offset]()
			{
				HttpRequest->ProcessRequest();
				UE_LOG(LogGridly, Log, TEXT("Requesting view ID: %s, with offset: %d, limit: %d"), *ViewId, Offset, Limit);
			}, 1.f, false);
		}
		else
		{
			HttpRequest->ProcessRequest();
			UE_LOG(LogGridly, Log, TEXT("Requesting view ID: %s, with offset: %d, limit: %d"), *ViewId, Offset, Limit);
			FPlatformProcess::Sleep(1.f);
		}
	}
	else
	{
		OnSuccess.Broadcast(PolyglotTextDatas, 1.f, FGridlyResult::Success);
		if (OnSuccessDelegate.IsBound())
			OnSuccessDelegate.Execute(PolyglotTextDatas);
	}
}

void UGridlyTask_DownloadLocalizedTexts::OnProcessRequestComplete(FHttpRequestPtr HttpRequestPtr,
	FHttpResponsePtr HttpResponsePtr, bool bSuccess)
{
	if (bSuccess && HttpResponsePtr->GetResponseCode() == EHttpResponseCodes::Ok)
	{
		// Header

		TArray<FString> Headers = HttpResponsePtr->GetAllHeaders();
		for (int i = 0; i < Headers.Num(); i++)
		{
			UE_LOG(LogGridly, Verbose, TEXT("%s"), *Headers[i]);
		}

		// Convert from JSON to texts

		const FString Content = HttpResponsePtr->GetContentAsString();
		UE_LOG(LogGridly, Verbose, TEXT("%s"), *Content);

		TMap<FString, FPolyglotTextData> PolyglotTextDataMap;
		TArray<FGridlyTableRow> TableRows;

		if (FJsonObjectConverter::JsonArrayStringToUStruct(Content, &TableRows, 0, 0))
		{
			// An empty page (e.g. an empty view) is valid; only a JSON parse failure is an error.
			// TableRowsToPolyglotTextDatas returns false when there are no rows, so its result is not checked.
			FGridlyLocalizedTextConverter::TableRowsToPolyglotTextDatas(TableRows, PolyglotTextDataMap);

			// Merge into the accumulated results. The same record can be present in several views
			// (e.g. one view per language), so combine them instead of producing duplicate entries.
			for (TPair<FString, FPolyglotTextData>& Pair : PolyglotTextDataMap)
			{
				if (const int32* ExistingIndex = PolyglotTextDataIndexByKey.Find(Pair.Key))
				{
					FPolyglotTextData& Existing = PolyglotTextDatas[*ExistingIndex];
					if (Existing.GetNativeString().IsEmpty() && !Pair.Value.GetNativeString().IsEmpty())
					{
						Existing.SetNativeString(Pair.Value.GetNativeString());
						Existing.SetNativeCulture(Pair.Value.GetNativeCulture());
					}
					for (const FString& Culture : Pair.Value.GetLocalizedCultures())
					{
						FString ExistingString;
						if (!Existing.GetLocalizedString(Culture, ExistingString) || ExistingString.IsEmpty())
						{
							FString NewString;
							Pair.Value.GetLocalizedString(Culture, NewString);
							Existing.AddLocalizedString(Culture, NewString);
						}
					}
				}
				else
				{
					PolyglotTextDataIndexByKey.Add(Pair.Key, PolyglotTextDatas.Add(MoveTemp(Pair.Value)));
				}
			}

			// X-Total-Count is the record count of the current view only; paginate against it.
			const int ViewIdTotalCount = FCString::Atoi(*HttpResponsePtr->GetHeader("X-Total-Count"));
			TotalCount += CurrentOffset == 0 ? ViewIdTotalCount : 0;
			ReceivedCount += TableRows.Num();

			const float EstimatedProgressViewIds =
				static_cast<float>(CurrentViewIdIndex) / static_cast<float>(FMath::Max(1, ViewIds.Num()));
			const float EstimatedProgressPagination =
				static_cast<float>(ReceivedCount) / static_cast<float>(FMath::Max(1, TotalCount));
			const float EstimatedProgress = (EstimatedProgressViewIds + EstimatedProgressPagination) / 2.f;

			OnProgress.Broadcast(PolyglotTextDatas, EstimatedProgress, FGridlyResult::Success);
			if (OnProgressDelegate.IsBound())
				OnProgressDelegate.Execute(PolyglotTextDatas, EstimatedProgress);

			// Stop paging this view once the total is reached, or if the server returned a short/empty page.
			if (TableRows.Num() > 0 && (CurrentOffset + Limit) < ViewIdTotalCount)
			{
				RequestPage(CurrentViewIdIndex, CurrentOffset + Limit);
			}
			else
			{
				RequestPage(CurrentViewIdIndex + 1, 0);
			}
		}
		else
		{
			const FGridlyResult FailResult = FGridlyResult{"Failed to parse downloaded content"};
			OnFail.Broadcast(PolyglotTextDatas, 1.f, FailResult);
			if (OnFailDelegate.IsBound())
				OnFailDelegate.Execute(PolyglotTextDatas, FailResult);
		}
	}
	else
	{
		const FGridlyResult FailResult = FGridlyResult{"Failed to connect to Gridly"};
		OnFail.Broadcast(PolyglotTextDatas, 1.f, FailResult);
		if (OnFailDelegate.IsBound())
			OnFailDelegate.Execute(PolyglotTextDatas, FailResult);
	}
}

UGridlyTask_DownloadLocalizedTexts* UGridlyTask_DownloadLocalizedTexts::DownloadLocalizedTexts(const UObject* WorldContextObject)
{
	const auto DownloadLocalizedTexts = NewObject<UGridlyTask_DownloadLocalizedTexts>();
	DownloadLocalizedTexts->WorldContextObject = WorldContextObject;
	return DownloadLocalizedTexts;
}
