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

package com.defold.extension.pipeline;

import java.io.IOException;

import com.dynamo.bob.Builder;
import com.dynamo.bob.BuilderParams;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Task;
import com.dynamo.bob.fs.IResource;

/** Explicit setup request from the editor, never a dependency of a baked asset. */
@BuilderParams(name = "Install Lightbaker host", inExts = {".lightbakerhost"}, outExt = ".lightbakerhostc")
public final class HostInstallBuilder extends Builder {
    private static final String REQUEST = "lightbaker/editor/resources/install.lightbakerhost";

    @Override
    public Task create(IResource input) throws CompileExceptionError {
        // Only a direct request as the first --build-input authorizes installation.
        // Ordinary project builds and references to this resource must stay offline.
        String first = project.option("build-input", "");
        if (!REQUEST.equals(first) && !("/" + REQUEST).equals(first)) {
            throw new CompileExceptionError(input, 0, "Request host installation from a Lightbaker editor command.");
        }
        try {
            // Complete setup before Bob schedules the selected bakes in parallel.
            // There is no compiled game resource or cacheable output for this input.
            System.out.println(HostInstaller.install(project.getRootDirectory()));
            return null;
        } catch (IOException error) {
            throw new CompileExceptionError(input, 0, error.getMessage());
        }
    }

    @Override
    public void build(Task task) {
        throw new AssertionError("Host installation does not produce a build task");
    }
}
