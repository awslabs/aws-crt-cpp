/**
 * Copyright Amazon.com, Inc. or its affiliates. All Rights Reserved.
 * SPDX-License-Identifier: Apache-2.0.
 */
#include <aws/crt/Api.h>
#include <aws/crt/io/RetryStrategy.h>
#include <aws/testing/aws_test_harness.h>

#include <aws/io/retry_strategy.h>

#include <chrono>
#include <condition_variable>
#include <mutex>

using namespace Aws::Crt;

namespace
{
    struct FailedAttempt
    {
        Io::RetryErrorType errorType;
        size_t attemptedRetries;
        Optional<Io::RetryErrorType> previousErrorType;
    };

    struct SucceededAttempt
    {
        size_t attemptedRetries;
        Optional<Io::RetryErrorType> previousErrorType;
    };

    class RecordingDelegate : public Io::RetryStrategyDelegate
    {
      public:
        RecordingDelegate(size_t maxRetries, bool grantToken) : m_maxRetries(maxRetries), m_grantToken(grantToken) {}

        bool OnAcquireToken() override { return m_grantToken; }

        Optional<std::chrono::milliseconds> OnAttemptFailed(
            Io::RetryErrorType errorType,
            size_t attemptedRetries,
            const Optional<Io::RetryErrorType> &previousErrorType) override
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_failed.push_back({errorType, attemptedRetries, previousErrorType});
            if (errorType == Io::RetryErrorType::ClientError || attemptedRetries >= m_maxRetries)
            {
                return {};
            }
            return std::chrono::milliseconds(1);
        }

        void OnAttemptSucceeded(size_t attemptedRetries, const Optional<Io::RetryErrorType> &previousErrorType) override
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_succeeded.push_back({attemptedRetries, previousErrorType});
        }

        Vector<FailedAttempt> Failed()
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_failed;
        }

        Vector<SucceededAttempt> Succeeded()
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_succeeded;
        }

      private:
        size_t m_maxRetries;
        bool m_grantToken;
        std::mutex m_mutex;
        Vector<FailedAttempt> m_failed;
        Vector<SucceededAttempt> m_succeeded;
    };

    struct RetryCallbacks
    {
        std::mutex mutex;
        std::condition_variable signal;
        bool acquired = false;
        int acquireError = AWS_ERROR_SUCCESS;
        aws_retry_token *token = nullptr;
        int retryReadyCount = 0;
        int retryReadyError = AWS_ERROR_SUCCESS;

        bool WaitForToken()
        {
            std::unique_lock<std::mutex> lock(mutex);
            return signal.wait_for(lock, std::chrono::seconds(10), [this]() { return acquired; });
        }

        bool WaitForRetryReady(int count)
        {
            std::unique_lock<std::mutex> lock(mutex);
            return signal.wait_for(
                lock, std::chrono::seconds(10), [this, count]() { return retryReadyCount >= count; });
        }
    };

    void s_OnTokenAcquired(aws_retry_strategy *strategy, int errorCode, aws_retry_token *token, void *userData)
    {
        (void)strategy;
        auto *callbacks = static_cast<RetryCallbacks *>(userData);
        std::lock_guard<std::mutex> lock(callbacks->mutex);
        callbacks->acquired = true;
        callbacks->acquireError = errorCode;
        callbacks->token = token;
        callbacks->signal.notify_all();
    }

    void s_OnRetryReady(aws_retry_token *token, int errorCode, void *userData)
    {
        (void)token;
        auto *callbacks = static_cast<RetryCallbacks *>(userData);
        std::lock_guard<std::mutex> lock(callbacks->mutex);
        callbacks->retryReadyCount++;
        callbacks->retryReadyError = errorCode;
        callbacks->signal.notify_all();
    }
} // namespace

static int s_TestDelegateRetryStrategyFailedAttempts(struct aws_allocator *allocator, void *ctx)
{
    (void)ctx;
    {
        ApiHandle handle(allocator);

        auto delegate = MakeShared<RecordingDelegate>(allocator, 2, true);
        Io::RetryStrategyDelegateConfig config;
        config.Delegate = delegate;
        auto strategy = Io::RetryStrategy::CreateDelegate(config, allocator);
        ASSERT_NOT_NULL(strategy.get());

        RetryCallbacks callbacks;
        ASSERT_SUCCESS(aws_retry_strategy_acquire_retry_token(
            strategy->GetUnderlyingHandle(), nullptr, s_OnTokenAcquired, &callbacks, 0));
        ASSERT_TRUE(callbacks.WaitForToken());
        ASSERT_INT_EQUALS(AWS_ERROR_SUCCESS, callbacks.acquireError);
        ASSERT_NOT_NULL(callbacks.token);

        ASSERT_SUCCESS(aws_retry_strategy_schedule_retry(
            callbacks.token, AWS_RETRY_ERROR_TYPE_TRANSIENT, s_OnRetryReady, &callbacks));
        ASSERT_TRUE(callbacks.WaitForRetryReady(1));
        ASSERT_INT_EQUALS(AWS_ERROR_SUCCESS, callbacks.retryReadyError);

        ASSERT_SUCCESS(aws_retry_strategy_schedule_retry(
            callbacks.token, AWS_RETRY_ERROR_TYPE_THROTTLING, s_OnRetryReady, &callbacks));
        ASSERT_TRUE(callbacks.WaitForRetryReady(2));

        ASSERT_FAILS(aws_retry_strategy_schedule_retry(
            callbacks.token, AWS_RETRY_ERROR_TYPE_SERVER_ERROR, s_OnRetryReady, &callbacks));
        ASSERT_INT_EQUALS(AWS_IO_MAX_RETRIES_EXCEEDED, aws_last_error());

        aws_retry_token_release(callbacks.token);
        strategy.reset();

        auto failed = delegate->Failed();
        ASSERT_UINT_EQUALS(3u, failed.size());
        ASSERT_TRUE(failed[0].errorType == Io::RetryErrorType::Transient);
        ASSERT_UINT_EQUALS(0u, failed[0].attemptedRetries);
        ASSERT_FALSE(failed[0].previousErrorType.has_value());
        ASSERT_TRUE(failed[1].errorType == Io::RetryErrorType::Throttling);
        ASSERT_UINT_EQUALS(1u, failed[1].attemptedRetries);
        ASSERT_TRUE(failed[1].previousErrorType.value() == Io::RetryErrorType::Transient);
        ASSERT_TRUE(failed[2].errorType == Io::RetryErrorType::ServerError);
        ASSERT_UINT_EQUALS(2u, failed[2].attemptedRetries);
        ASSERT_TRUE(failed[2].previousErrorType.value() == Io::RetryErrorType::Throttling);
    }

    return AWS_OP_SUCCESS;
}

AWS_TEST_CASE(DelegateRetryStrategyFailedAttempts, s_TestDelegateRetryStrategyFailedAttempts)

static int s_TestDelegateRetryStrategySuccessAfterRetry(struct aws_allocator *allocator, void *ctx)
{
    (void)ctx;
    {
        ApiHandle handle(allocator);

        auto delegate = MakeShared<RecordingDelegate>(allocator, 2, true);
        Io::RetryStrategyDelegateConfig config;
        config.Delegate = delegate;
        auto strategy = Io::RetryStrategy::CreateDelegate(config, allocator);
        ASSERT_NOT_NULL(strategy.get());

        RetryCallbacks callbacks;
        ASSERT_SUCCESS(aws_retry_strategy_acquire_retry_token(
            strategy->GetUnderlyingHandle(), nullptr, s_OnTokenAcquired, &callbacks, 0));
        ASSERT_TRUE(callbacks.WaitForToken());
        ASSERT_NOT_NULL(callbacks.token);

        ASSERT_SUCCESS(aws_retry_strategy_schedule_retry(
            callbacks.token, AWS_RETRY_ERROR_TYPE_TRANSIENT, s_OnRetryReady, &callbacks));
        ASSERT_TRUE(callbacks.WaitForRetryReady(1));

        ASSERT_SUCCESS(aws_retry_token_record_success(callbacks.token));
        aws_retry_token_release(callbacks.token);
        strategy.reset();

        auto succeeded = delegate->Succeeded();
        ASSERT_UINT_EQUALS(1u, succeeded.size());
        ASSERT_UINT_EQUALS(1u, succeeded[0].attemptedRetries);
        ASSERT_TRUE(succeeded[0].previousErrorType.value() == Io::RetryErrorType::Transient);
    }

    return AWS_OP_SUCCESS;
}

AWS_TEST_CASE(DelegateRetryStrategySuccessAfterRetry, s_TestDelegateRetryStrategySuccessAfterRetry)

static int s_TestDelegateRetryStrategyDeniedToken(struct aws_allocator *allocator, void *ctx)
{
    (void)ctx;
    {
        ApiHandle handle(allocator);

        auto delegate = MakeShared<RecordingDelegate>(allocator, 2, false);
        Io::RetryStrategyDelegateConfig config;
        config.Delegate = delegate;
        auto strategy = Io::RetryStrategy::CreateDelegate(config, allocator);
        ASSERT_NOT_NULL(strategy.get());

        RetryCallbacks callbacks;
        ASSERT_SUCCESS(aws_retry_strategy_acquire_retry_token(
            strategy->GetUnderlyingHandle(), nullptr, s_OnTokenAcquired, &callbacks, 0));
        ASSERT_TRUE(callbacks.WaitForToken());
        ASSERT_INT_EQUALS(AWS_IO_RETRY_PERMISSION_DENIED, callbacks.acquireError);
        ASSERT_NULL(callbacks.token);
    }

    return AWS_OP_SUCCESS;
}

AWS_TEST_CASE(DelegateRetryStrategyDeniedToken, s_TestDelegateRetryStrategyDeniedToken)
