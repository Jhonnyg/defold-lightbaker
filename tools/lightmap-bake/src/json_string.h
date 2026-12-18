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

#ifndef LIGHTBAKER_JSON_STRING_H
#define LIGHTBAKER_JSON_STRING_H

#include <ostream>

namespace lightbaker
{
    struct JsonString
    {
        const char* value;
    };

    inline std::ostream& operator<<(std::ostream& stream, JsonString text)
    {
        static const char hex[] = "0123456789abcdef";
        stream << '"';
        while (*text.value)
        {
            unsigned char character = *text.value++;
            switch (character)
            {
                case '\\': stream << "\\\\"; break;
                case '"': stream << "\\\""; break;
                case '\b': stream << "\\b"; break;
                case '\f': stream << "\\f"; break;
                case '\n': stream << "\\n"; break;
                case '\r': stream << "\\r"; break;
                case '\t': stream << "\\t"; break;
                default:
                    if (character < 0x20)
                        stream << "\\u00" << hex[character >> 4] << hex[character & 15];
                    else
                        stream << static_cast<char>(character);
                    break;
            }
        }
        return stream << '"';
    }
}

#endif
