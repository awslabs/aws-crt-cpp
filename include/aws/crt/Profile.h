#pragma once

/**
 * Copyright Amazon.com, Inc. or its affiliates. All Rights Reserved.
 * SPDX-License-Identifier: Apache-2.0.
 */

#include <aws/crt/Exports.h>
#include <aws/crt/Types.h>

#include <memory>

struct aws_profile;
struct aws_profile_collection;

namespace Aws
{
    namespace Crt
    {
        enum class ProfileSourceType
        {
            Config,
            Credentials,
        };

        enum class ProfileSectionType
        {
            Profile,
            SsoSession,
            Services,
        };

        struct AWS_CRT_CPP_API ProfileCollectionConfig
        {
            ProfileCollectionConfig() noexcept;

            ByteCursor ConfigFileNameOverride;
            ByteCursor CredentialsFileNameOverride;
        };

        class AWS_CRT_CPP_API Profile final
        {
          public:
            bool HasProperty(ByteCursor name) const noexcept;
            Optional<String> GetProperty(ByteCursor name) const noexcept;
            Optional<String> GetSubProperty(ByteCursor propertyName, ByteCursor subPropertyName) const noexcept;
            explicit operator bool() const noexcept { return m_profile != nullptr; }

          private:
            friend class ProfileCollection;

            Profile(
                const std::shared_ptr<aws_profile_collection> &collection,
                const aws_profile *profile,
                Allocator *allocator) noexcept;

            std::shared_ptr<aws_profile_collection> m_collection;
            const aws_profile *m_profile;
            Allocator *m_allocator;
        };

        class AWS_CRT_CPP_API ProfileCollection final
        {
          public:
            static std::shared_ptr<ProfileCollection> CreateFromFile(
                ByteCursor filePath,
                ProfileSourceType source,
                Allocator *allocator = ApiAllocator()) noexcept;

            static std::shared_ptr<ProfileCollection> CreateFromFiles(
                const ProfileCollectionConfig &config = ProfileCollectionConfig(),
                Allocator *allocator = ApiAllocator()) noexcept;

            static std::shared_ptr<ProfileCollection> CreateFromBuffer(
                ByteCursor contents,
                ProfileSourceType source,
                Allocator *allocator = ApiAllocator()) noexcept;

            Optional<Profile> GetProfile(ByteCursor name) const noexcept;
            Optional<Profile> GetSection(ProfileSectionType type, ByteCursor name) const noexcept;

            static String ResolveProfileName(
                ByteCursor overrideName = ByteCursor{0, nullptr},
                Allocator *allocator = ApiAllocator()) noexcept;

            explicit operator bool() const noexcept { return m_collection != nullptr; }

            /// @private
            ProfileCollection(aws_profile_collection *collection, Allocator *allocator) noexcept;

            /// @private
            aws_profile_collection *GetUnderlyingHandle() const noexcept { return m_collection.get(); }

          private:
            std::shared_ptr<aws_profile_collection> m_collection;
            Allocator *m_allocator;
        };
    } // namespace Crt
} // namespace Aws
