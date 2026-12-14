/**
 * Copyright Amazon.com, Inc. or its affiliates. All Rights Reserved.
 * SPDX-License-Identifier: Apache-2.0.
 */
#include <aws/crt/io/RetryStrategy.h>

#include <aws/crt/Api.h>
#include <aws/crt/io/Bootstrap.h>

#include <aws/common/clock.h>
#include <aws/common/task_scheduler.h>
#include <aws/io/channel_bootstrap.h>
#include <aws/io/event_loop.h>

#include <algorithm>

namespace Aws
{
    namespace Crt
    {
        namespace Io
        {
            namespace
            {
                class DelegateRetryStrategy
                {
                  public:
                    DelegateRetryStrategy(
                        const std::shared_ptr<RetryStrategyDelegate> &delegate,
                        aws_event_loop_group *eventLoopGroup,
                        Allocator *allocator);

                    ~DelegateRetryStrategy() { aws_event_loop_group_release(m_eventLoopGroup); }

                    aws_retry_strategy *SeatForCInterop(const std::shared_ptr<DelegateRetryStrategy> &selfRef)
                    {
                        AWS_FATAL_ASSERT(this == selfRef.get());
                        m_selfReference = selfRef;
                        return &m_strategy;
                    }

                    void ReleaseFromCInterop() { m_selfReference = nullptr; }

                    RetryStrategyDelegate &GetDelegate() noexcept { return *m_delegate; }

                    aws_event_loop *GetNextEventLoop() noexcept
                    {
                        return aws_event_loop_group_get_next_loop(m_eventLoopGroup);
                    }

                  private:
                    aws_retry_strategy m_strategy;
                    std::shared_ptr<RetryStrategyDelegate> m_delegate;
                    aws_event_loop_group *m_eventLoopGroup;
                    std::shared_ptr<DelegateRetryStrategy> m_selfReference;
                };

                struct DelegateRetryToken
                {
                    aws_retry_token base;
                    aws_event_loop *eventLoop;
                    aws_task task;
                    size_t attemptedRetries;
                    Optional<RetryErrorType> previousErrorType;
                    aws_retry_strategy_on_retry_token_acquired_fn *onAcquired;
                    aws_retry_strategy_on_retry_ready_fn *onRetryReady;
                    void *userData;
                };

                void DestroyStrategy(aws_retry_strategy *strategy)
                {
                    static_cast<DelegateRetryStrategy *>(strategy->impl)->ReleaseFromCInterop();
                }

                void OnTokenAcquireReady(aws_task *task, void *arg, aws_task_status status)
                {
                    (void)task;
                    auto *token = static_cast<DelegateRetryToken *>(arg);
                    auto *self = static_cast<DelegateRetryStrategy *>(token->base.retry_strategy->impl);
                    if (status != AWS_TASK_STATUS_RUN_READY)
                    {
                        token->onAcquired(
                            token->base.retry_strategy, AWS_ERROR_IO_OPERATION_CANCELLED, nullptr, token->userData);
                        aws_retry_token_release(&token->base);
                        return;
                    }

                    if (!self->GetDelegate().OnAcquireToken())
                    {
                        token->onAcquired(
                            token->base.retry_strategy, AWS_IO_RETRY_PERMISSION_DENIED, nullptr, token->userData);
                        aws_retry_token_release(&token->base);
                        return;
                    }

                    token->onAcquired(token->base.retry_strategy, AWS_ERROR_SUCCESS, &token->base, token->userData);
                }

                int AcquireToken(
                    aws_retry_strategy *strategy,
                    const aws_byte_cursor *partitionId,
                    aws_retry_strategy_on_retry_token_acquired_fn *onAcquired,
                    void *userData,
                    uint64_t timeoutMs)
                {
                    (void)partitionId;
                    (void)timeoutMs;
                    auto *self = static_cast<DelegateRetryStrategy *>(strategy->impl);
                    auto *token = New<DelegateRetryToken>(strategy->allocator);
                    token->base.allocator = strategy->allocator;
                    token->base.retry_strategy = strategy;
                    token->base.impl = token;
                    aws_atomic_init_int(&token->base.ref_count, 1u);
                    aws_retry_strategy_acquire(strategy);
                    token->eventLoop = self->GetNextEventLoop();
                    token->onAcquired = onAcquired;
                    token->userData = userData;

                    aws_task_init(&token->task, OnTokenAcquireReady, token, "DelegateRetryTokenAcquired");
                    aws_event_loop_schedule_task_now(token->eventLoop, &token->task);
                    return AWS_OP_SUCCESS;
                }

                void OnRetryReady(aws_task *task, void *arg, aws_task_status status)
                {
                    (void)task;
                    auto *token = static_cast<DelegateRetryToken *>(arg);
                    if (status != AWS_TASK_STATUS_RUN_READY)
                    {
                        token->onRetryReady(&token->base, AWS_ERROR_IO_OPERATION_CANCELLED, token->userData);
                        aws_retry_token_release(&token->base);
                        return;
                    }

                    token->onRetryReady(&token->base, AWS_ERROR_SUCCESS, token->userData);
                    aws_retry_token_release(&token->base);
                }

                int ScheduleRetry(
                    aws_retry_token *retryToken,
                    aws_retry_error_type errorType,
                    aws_retry_strategy_on_retry_ready_fn *onRetryReady,
                    void *userData)
                {
                    auto *self = static_cast<DelegateRetryStrategy *>(retryToken->retry_strategy->impl);
                    auto *token = static_cast<DelegateRetryToken *>(retryToken->impl);

                    const auto failure = static_cast<RetryErrorType>(errorType);
                    const auto delay =
                        self->GetDelegate().OnAttemptFailed(failure, token->attemptedRetries, token->previousErrorType);
                    token->previousErrorType = failure;
                    if (!delay.has_value())
                    {
                        return aws_raise_error(AWS_IO_MAX_RETRIES_EXCEEDED);
                    }

                    uint64_t now = 0;
                    if (aws_event_loop_current_clock_time(token->eventLoop, &now))
                    {
                        return AWS_OP_ERR;
                    }
                    const auto delayMs =
                        static_cast<uint64_t>((std::max)(delay->count(), std::chrono::milliseconds::rep(0)));

                    token->attemptedRetries++;
                    token->onRetryReady = onRetryReady;
                    token->userData = userData;
                    aws_retry_token_acquire(retryToken);
                    aws_task_init(&token->task, OnRetryReady, token, "DelegateRetryReady");
                    aws_event_loop_schedule_task_future(
                        token->eventLoop,
                        &token->task,
                        now + aws_timestamp_convert(delayMs, AWS_TIMESTAMP_MILLIS, AWS_TIMESTAMP_NANOS, nullptr));
                    return AWS_OP_SUCCESS;
                }

                int RecordSuccess(aws_retry_token *retryToken)
                {
                    auto *self = static_cast<DelegateRetryStrategy *>(retryToken->retry_strategy->impl);
                    auto *token = static_cast<DelegateRetryToken *>(retryToken->impl);
                    self->GetDelegate().OnAttemptSucceeded(token->attemptedRetries, token->previousErrorType);
                    return AWS_OP_SUCCESS;
                }

                void ReleaseToken(aws_retry_token *retryToken)
                {
                    aws_retry_strategy *strategy = retryToken->retry_strategy;
                    Delete(static_cast<DelegateRetryToken *>(retryToken->impl), retryToken->allocator);
                    aws_retry_strategy_release(strategy);
                }

                aws_retry_strategy_vtable DelegateRetryStrategyVtable = {
                    DestroyStrategy,
                    AcquireToken,
                    ScheduleRetry,
                    RecordSuccess,
                    ReleaseToken,
                };

                DelegateRetryStrategy::DelegateRetryStrategy(
                    const std::shared_ptr<RetryStrategyDelegate> &delegate,
                    aws_event_loop_group *eventLoopGroup,
                    Allocator *allocator)
                    : m_delegate(delegate), m_eventLoopGroup(aws_event_loop_group_acquire(eventLoopGroup))
                {
                    AWS_ZERO_STRUCT(m_strategy);
                    m_strategy.allocator = allocator;
                    m_strategy.vtable = &DelegateRetryStrategyVtable;
                    aws_atomic_init_int(&m_strategy.ref_count, 1u);
                    m_strategy.impl = this;
                }

                aws_exponential_backoff_retry_options ToBackoffOptions(
                    const RetryStrategyExponentialBackoffConfig &config)
                {
                    auto *bootstrap = (config.Bootstrap != nullptr)
                                          ? config.Bootstrap->GetUnderlyingHandle()
                                          : ApiHandle::GetOrCreateStaticDefaultClientBootstrap()->GetUnderlyingHandle();

                    aws_exponential_backoff_retry_options options;
                    AWS_ZERO_STRUCT(options);
                    options.el_group = bootstrap->event_loop_group;
                    options.max_retries = config.MaxRetries;
                    options.backoff_scale_factor_ms = config.BackoffScaleFactorMs;
                    options.max_backoff_secs = config.MaxBackoffSecs;
                    return options;
                }

                std::shared_ptr<RetryStrategy> WrapStrategy(aws_retry_strategy *strategy, Allocator *allocator)
                {
                    if (strategy == nullptr)
                    {
                        return nullptr;
                    }

                    return MakeShared<RetryStrategy>(allocator, strategy);
                }
            } // namespace

            RetryStrategy::RetryStrategy(aws_retry_strategy *strategy) noexcept
                : m_strategy(strategy, aws_retry_strategy_release)
            {
            }

            RetryStrategyDelegateConfig::RetryStrategyDelegateConfig() : Bootstrap(nullptr) {}

            RetryStrategyExponentialBackoffConfig::RetryStrategyExponentialBackoffConfig()
                : MaxRetries(0), BackoffScaleFactorMs(0), MaxBackoffSecs(0), Bootstrap(nullptr)
            {
            }

            RetryStrategyStandardConfig::RetryStrategyStandardConfig() : InitialBucketCapacity(0) {}

            std::shared_ptr<RetryStrategy> RetryStrategy::CreateStandard(
                const RetryStrategyStandardConfig &config,
                Allocator *allocator)
            {
                aws_standard_retry_options options;
                AWS_ZERO_STRUCT(options);
                options.backoff_retry_options = ToBackoffOptions(config.BackoffConfig);
                options.initial_bucket_capacity = config.InitialBucketCapacity;
                return WrapStrategy(aws_retry_strategy_new_standard(allocator, &options), allocator);
            }

            std::shared_ptr<RetryStrategy> RetryStrategy::CreateExponentialBackoff(
                const RetryStrategyExponentialBackoffConfig &config,
                Allocator *allocator)
            {
                auto options = ToBackoffOptions(config);
                return WrapStrategy(aws_retry_strategy_new_exponential_backoff(allocator, &options), allocator);
            }

            std::shared_ptr<RetryStrategy> RetryStrategy::CreateDelegate(
                const RetryStrategyDelegateConfig &config,
                Allocator *allocator)
            {
                auto *bootstrap = (config.Bootstrap != nullptr)
                                      ? config.Bootstrap->GetUnderlyingHandle()
                                      : ApiHandle::GetOrCreateStaticDefaultClientBootstrap()->GetUnderlyingHandle();

                auto strategy = MakeShared<DelegateRetryStrategy>(
                    allocator, config.Delegate, bootstrap->event_loop_group, allocator);
                return MakeShared<RetryStrategy>(allocator, strategy->SeatForCInterop(strategy));
            }
        } // namespace Io
    } // namespace Crt
} // namespace Aws
