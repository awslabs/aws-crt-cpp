#pragma once
/**
 * Copyright Amazon.com, Inc. or its affiliates. All Rights Reserved.
 * SPDX-License-Identifier: Apache-2.0.
 */
#include <aws/crt/Optional.h>
#include <aws/crt/Types.h>

#include <aws/io/retry_strategy.h>

#include <chrono>
#include <memory>

namespace Aws
{
    namespace Crt
    {
        namespace Io
        {
            class ClientBootstrap;

            /**
             * The kind of failure a CRT component reports for a failed attempt.
             */
            enum class RetryErrorType
            {
                /** A transient failure, such as a connection error or a timeout. */
                Transient = AWS_RETRY_ERROR_TYPE_TRANSIENT,
                /** The service throttled the request. */
                Throttling = AWS_RETRY_ERROR_TYPE_THROTTLING,
                /** The service failed to handle the request. */
                ServerError = AWS_RETRY_ERROR_TYPE_SERVER_ERROR,
                /** The request was invalid. CRT components do not retry these. */
                ClientError = AWS_RETRY_ERROR_TYPE_CLIENT_ERROR,
            };

            /**
             * Retry decisions supplied by the caller, for RetryStrategy::CreateDelegate. The retry strategy tracks
             * each operation's attempts and calls the delegate from CRT event loop threads, so implementations must
             * be thread-safe.
             */
            class AWS_CRT_CPP_API RetryStrategyDelegate
            {
              public:
                virtual ~RetryStrategyDelegate() = default;

                /**
                 * Called before an operation's first attempt.
                 *
                 * @return false to fail the operation without making an attempt.
                 */
                virtual bool OnAcquireToken() = 0;

                /**
                 * Called after a failed attempt.
                 *
                 * @param errorType the kind of failure.
                 * @param attemptedRetries retries already made for this operation.
                 * @param previousErrorType the failure of the previous attempt, empty for the first attempt.
                 * @return the delay before the next attempt, or an empty Optional to stop retrying.
                 */
                virtual Optional<std::chrono::milliseconds> OnAttemptFailed(
                    RetryErrorType errorType,
                    size_t attemptedRetries,
                    const Optional<RetryErrorType> &previousErrorType) = 0;

                /**
                 * Called after a successful attempt.
                 *
                 * @param attemptedRetries retries made before the attempt succeeded.
                 * @param previousErrorType the failure of the previous attempt, empty if there were no retries.
                 */
                virtual void OnAttemptSucceeded(
                    size_t attemptedRetries,
                    const Optional<RetryErrorType> &previousErrorType) = 0;
            };

            /**
             * Configuration options for a retry strategy whose retry decisions are made by a delegate
             */
            struct AWS_CRT_CPP_API RetryStrategyDelegateConfig
            {
                RetryStrategyDelegateConfig();

                /**
                 * Makes the retry decisions. The strategy keeps it alive.
                 */
                std::shared_ptr<RetryStrategyDelegate> Delegate;

                /**
                 * Connection bootstrap whose event loop group schedules retries
                 *
                 * Note: If null, then the default ClientBootstrap is used
                 * (see Aws::Crt::ApiHandle::GetOrCreateStaticDefaultClientBootstrap)
                 */
                ClientBootstrap *Bootstrap;
            };

            /**
             * Configuration options for an exponential backoff retry strategy
             */
            struct AWS_CRT_CPP_API RetryStrategyExponentialBackoffConfig
            {
                RetryStrategyExponentialBackoffConfig();

                /**
                 * Maximum number of retries. 0 uses the aws-c-io default.
                 */
                size_t MaxRetries;

                /**
                 * Scaling factor for the backoff, in milliseconds. 0 uses the aws-c-io default (500).
                 */
                uint32_t BackoffScaleFactorMs;

                /**
                 * Maximum delay between retries, in seconds. 0 uses the aws-c-io default (20).
                 */
                uint32_t MaxBackoffSecs;

                /**
                 * Connection bootstrap whose event loop group schedules retries
                 *
                 * Note: If null, then the default ClientBootstrap is used
                 * (see Aws::Crt::ApiHandle::GetOrCreateStaticDefaultClientBootstrap)
                 */
                ClientBootstrap *Bootstrap;
            };

            /**
             * Configuration options for a standard retry strategy, exponential backoff with a retry token bucket
             */
            struct AWS_CRT_CPP_API RetryStrategyStandardConfig
            {
                RetryStrategyStandardConfig();

                /**
                 * Backoff options for the strategy. A MaxRetries of 0 uses the standard default (3).
                 */
                RetryStrategyExponentialBackoffConfig BackoffConfig;

                /**
                 * Capacity of the retry token bucket. 0 uses the aws-c-io default (500).
                 */
                size_t InitialBucketCapacity;
            };

            /**
             * C++ binding over a CRT aws_retry_strategy. Owns a reference to the strategy and releases it on
             * destruction. Anything the strategy is handed to acquires its own reference.
             */
            class AWS_CRT_CPP_API RetryStrategy final
            {
              public:
                RetryStrategy(const RetryStrategy &) = delete;
                RetryStrategy &operator=(const RetryStrategy &) = delete;
                ~RetryStrategy() noexcept = default;

                /**
                 * Creates a standard retry strategy
                 */
                static std::shared_ptr<RetryStrategy> CreateStandard(
                    const RetryStrategyStandardConfig &config,
                    Allocator *allocator = ApiAllocator());

                /**
                 * Creates an exponential backoff retry strategy
                 */
                static std::shared_ptr<RetryStrategy> CreateExponentialBackoff(
                    const RetryStrategyExponentialBackoffConfig &config,
                    Allocator *allocator = ApiAllocator());

                /**
                 * Creates a strategy whose retry decisions are made by a delegate
                 */
                static std::shared_ptr<RetryStrategy> CreateDelegate(
                    const RetryStrategyDelegateConfig &config,
                    Allocator *allocator = ApiAllocator());

                /// @private
                /// Takes ownership of an already-created handle.
                explicit RetryStrategy(aws_retry_strategy *strategy) noexcept;

                /// @private
                aws_retry_strategy *GetUnderlyingHandle() const noexcept { return m_strategy.get(); }

              private:
                ScopedResource<aws_retry_strategy> m_strategy;
            };
        } // namespace Io
    } // namespace Crt
} // namespace Aws
