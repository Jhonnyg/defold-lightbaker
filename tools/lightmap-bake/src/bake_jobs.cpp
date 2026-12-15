// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

#include "bake_jobs.h"

#if defined(LIGHTBAKER_HAS_DLIB)
#include <dmsdk/dlib/atomic.h>
#include <dmsdk/dlib/math.h>
#include <dmsdk/dlib/thread.h>
#include <thread> // hardware_concurrency
#endif

namespace lightbaker
{
#if defined(LIGHTBAKER_HAS_DLIB)
    struct BakeQueue
    {
        BakeJob        m_Job;
        const void*    m_Context;
        uint32_t       m_Count;
        int32_atomic_t m_Next;
    };

    struct BakeWorker
    {
        BakeQueue* m_Queue;
        uint64_t   m_Rays;
    };

    static void RunWorker(void* data)
    {
        BakeWorker* worker = (BakeWorker*)data;
        BakeQueue* queue = worker->m_Queue;

        // Only job assignment is shared. Counting every ray with an atomic
        // increment causes the workers to compete for the same cache line.
        uint64_t rays = 0;
        for (;;)
        {
            uint32_t index = (uint32_t)dmAtomicIncrement32(&queue->m_Next);
            if (index >= queue->m_Count)
            {
                break;
            }

            rays += queue->m_Job(queue->m_Context, index);
        }

        worker->m_Rays = rays;
    }

#endif

    uint64_t RunBakeJobs(const char* name, BakeJob job, const void* context, uint32_t count, uint32_t jobs_per_worker)
    {
        uint64_t rays = 0;
#if defined(LIGHTBAKER_HAS_DLIB)
        const uint32_t MAX_WORKERS = 32;
        const uint32_t STACK_SIZE = 512 * 1024;
        const uint32_t cores = dmMath::Max(1u, std::thread::hardware_concurrency());
        const uint32_t batches = count ? 1 + (count - 1) / jobs_per_worker : 0;
        const uint32_t worker_count = dmMath::Min(dmMath::Min(cores, MAX_WORKERS), batches);
        if (worker_count > 1)
        {
            BakeQueue queue = { job, context, count, 0 };
            BakeWorker workers[MAX_WORKERS];
            dmThread::Thread threads[MAX_WORKERS];
            for (uint32_t i = 1; i < worker_count; ++i)
            {
                workers[i].m_Queue = &queue;
                threads[i] = dmThread::New(RunWorker, STACK_SIZE, &workers[i], name);
            }

            workers[0].m_Queue = &queue;
            RunWorker(&workers[0]);
            rays = workers[0].m_Rays;
            for (uint32_t i = 1; i < worker_count; ++i)
            {
                dmThread::Join(threads[i]);
                rays += workers[i].m_Rays;
            }

            return rays;
        }

#else
        // A tools-only SDK can build the lightmap and probe baker without dlib.
        (void)name;
        (void)jobs_per_worker;
#endif
        for (uint32_t i = 0; i < count; ++i)
        {
            rays += job(context, i);
        }

        return rays;
    }

}
