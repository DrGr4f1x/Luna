//
// This code is licensed under the MIT License (MIT).
// THIS CODE IS PROVIDED *AS IS* WITHOUT WARRANTY OF
// ANY KIND, EITHER EXPRESS OR IMPLIED, INCLUDING ANY
// IMPLIED WARRANTIES OF FITNESS FOR A PARTICULAR
// PURPOSE, MERCHANTABILITY, OR NON-INFRINGEMENT.
//
// Author:  David Elder
//

#pragma once

namespace Luna
{

class IQueue
{
public:
	virtual ~IQueue() = default;

	virtual uint64_t IncrementFence() = 0;
	virtual bool IsFenceComplete(uint64_t fenceValue) = 0;
	virtual void StallForFence(uint64_t fenceValue) = 0;
	virtual void StallForProducer(const IQueue* producer) = 0;
	virtual void WaitForFence(uint64_t fenceValue) = 0;

	void WaitForIdle()
	{
		WaitForFence(IncrementFence());
	}

	virtual uint64_t GetNextFenceValue() const noexcept = 0;
	virtual uint64_t GetLastSubmittedFenceValue() const noexcept = 0;
	virtual uint64_t GetLastCompletedFenceValue() const noexcept = 0;
};

} // namespace Luna
