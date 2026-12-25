#include <Hes/IPC/Rpc/JsonRpc.h>

#if HES_IPC_HAS_RPC

#include <nlohmann/json.hpp>

#include <string>

namespace Hes::IPC::Rpc
{

namespace
{
using Json = nlohmann::json;

Result<Json> parseEmbeddedJson(std::string_view rawJson, std::string_view fieldName) noexcept
{
    try
    {
        if (rawJson.empty())
        {
            return Json::object();
        }
        Json parsed = Json::parse(rawJson.begin(), rawJson.end(), nullptr, false);
        if (parsed.is_discarded())
        {
            return makeUnexpected(
                ErrorCode::InvalidJson,
                "Invalid JSON payload for field '" + std::string(fieldName) + "'");
        }
        return parsed;
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::InvalidJson, "Failed to parse embedded JSON");
    }
}

Result<std::string> extractIdString(const Json& envelope) noexcept
{
    try
    {
        const auto it = envelope.find("id");
        if (it == envelope.end() || it->is_null())
        {
            return std::string{};
        }
        if (it->is_string())
        {
            return it->get<std::string>();
        }
        if (it->is_number_integer())
        {
            return std::to_string(it->get<std::int64_t>());
        }
        if (it->is_number_unsigned())
        {
            return std::to_string(it->get<std::uint64_t>());
        }
        return makeUnexpected(ErrorCode::InvalidJson, "JSON-RPC 'id' must be a string, integer, or null");
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::InvalidJson, "Failed to decode JSON-RPC 'id'");
    }
}

Result<std::uint32_t> extractOptionalUint32(
    const Json& envelope,
    const char* key,
    std::uint32_t defaultValue) noexcept
{
    try
    {
        const auto it = envelope.find(key);
        if (it == envelope.end() || it->is_null())
        {
            return defaultValue;
        }
        if (!it->is_number_unsigned() && !it->is_number_integer())
        {
            return makeUnexpected(
                ErrorCode::InvalidJson,
                std::string("JSON-RPC field '") + key + "' must be a non-negative integer");
        }
        if (it->is_number_integer())
        {
            const auto v = it->get<std::int64_t>();
            if (v < 0 || v > 0xFFFFFFFFLL)
            {
                return makeUnexpected(
                    ErrorCode::InvalidJson,
                    std::string("JSON-RPC field '") + key + "' out of uint32 range");
            }
            return static_cast<std::uint32_t>(v);
        }
        const auto v = it->get<std::uint64_t>();
        if (v > 0xFFFFFFFFULL)
        {
            return makeUnexpected(
                ErrorCode::InvalidJson,
                std::string("JSON-RPC field '") + key + "' out of uint32 range");
        }
        return static_cast<std::uint32_t>(v);
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::InvalidJson, "Failed to decode JSON-RPC version field");
    }
}
} // namespace

Result<std::string> serializeRpcRequest(const RpcRequest& request) noexcept
{
    try
    {
        if (request.method.empty())
        {
            return makeUnexpected(ErrorCode::InvalidArgument, "RpcRequest.method must not be empty");
        }

        auto paramsRes = parseEmbeddedJson(request.paramsJson, "params");
        if (!paramsRes)
        {
            return std::unexpected(paramsRes.error());
        }

        Json envelope = Json::object();
        envelope["jsonrpc"]       = "2.0";
        envelope["protocolMajor"] = request.protocolMajor;
        envelope["protocolMinor"] = request.protocolMinor;
        envelope["id"]            = request.requestId;
        envelope["method"]        = request.method;
        envelope["params"]        = std::move(*paramsRes);

        return envelope.dump(-1, ' ', false, Json::error_handler_t::strict);
    }
    catch (const Json::exception& ex)
    {
        return makeUnexpected(ErrorCode::InvalidJson, ex.what());
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::OutOfMemory, "Failed to serialize RpcRequest");
    }
}

Result<RpcRequest> parseRpcRequest(std::string_view jsonText) noexcept
{
    try
    {
        if (jsonText.empty())
        {
            return makeUnexpected(ErrorCode::InvalidJson, "Empty JSON-RPC request");
        }

        Json envelope = Json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
        if (envelope.is_discarded() || !envelope.is_object())
        {
            return makeUnexpected(ErrorCode::InvalidJson, "JSON-RPC request must be a valid JSON object");
        }

        const auto verIt = envelope.find("jsonrpc");
        if (verIt == envelope.end() || !verIt->is_string() || verIt->get_ref<const std::string&>() != "2.0")
        {
            return makeUnexpected(ErrorCode::InvalidJson, "JSON-RPC request missing 'jsonrpc': '2.0'");
        }

        const auto methodIt = envelope.find("method");
        if (methodIt == envelope.end() || !methodIt->is_string() || methodIt->get_ref<const std::string&>().empty())
        {
            return makeUnexpected(ErrorCode::InvalidJson, "JSON-RPC request missing non-empty string 'method'");
        }

        auto majorRes = extractOptionalUint32(envelope, "protocolMajor", kDefaultProtocolMajor);
        if (!majorRes)
        {
            return std::unexpected(majorRes.error());
        }
        auto minorRes = extractOptionalUint32(envelope, "protocolMinor", kDefaultProtocolMinor);
        if (!minorRes)
        {
            return std::unexpected(minorRes.error());
        }
        auto idRes = extractIdString(envelope);
        if (!idRes)
        {
            return std::unexpected(idRes.error());
        }

        RpcRequest req;
        req.protocolMajor = *majorRes;
        req.protocolMinor = *minorRes;
        req.requestId     = std::move(*idRes);
        req.method        = methodIt->get<std::string>();

        const auto paramsIt = envelope.find("params");
        if (paramsIt == envelope.end() || paramsIt->is_null())
        {
            req.paramsJson = "{}";
        }
        else
        {
            req.paramsJson = paramsIt->dump(-1, ' ', false, Json::error_handler_t::strict);
        }

        return req;
    }
    catch (const Json::exception& ex)
    {
        return makeUnexpected(ErrorCode::InvalidJson, ex.what());
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::InvalidJson, "Failed to parse JSON-RPC request");
    }
}

Result<std::string> serializeRpcResponse(const RpcResponse& response) noexcept
{
    try
    {
        Json envelope = Json::object();
        envelope["jsonrpc"]       = "2.0";
        envelope["protocolMajor"] = response.protocolMajor;
        envelope["protocolMinor"] = response.protocolMinor;
        envelope["id"]            = response.requestId;

        if (response.ok)
        {
            auto resultRes = parseEmbeddedJson(response.resultJson, "result");
            if (!resultRes)
            {
                return std::unexpected(resultRes.error());
            }
            envelope["result"] = std::move(*resultRes);
        }
        else
        {
            Json errObj = Json::object();
            errObj["code"]    = response.error.code;
            errObj["message"] = response.error.message;
            if (!response.error.errorKey.empty())
            {
                errObj["errorKey"] = response.error.errorKey;
            }
            if (!response.error.dataJson.empty())
            {
                auto dataRes = parseEmbeddedJson(response.error.dataJson, "error.data");
                if (!dataRes)
                {
                    return std::unexpected(dataRes.error());
                }
                errObj["data"] = std::move(*dataRes);
            }
            envelope["error"] = std::move(errObj);
        }

        return envelope.dump(-1, ' ', false, Json::error_handler_t::strict);
    }
    catch (const Json::exception& ex)
    {
        return makeUnexpected(ErrorCode::InvalidJson, ex.what());
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::OutOfMemory, "Failed to serialize RpcResponse");
    }
}

Result<RpcResponse> parseRpcResponse(std::string_view jsonText) noexcept
{
    try
    {
        if (jsonText.empty())
        {
            return makeUnexpected(ErrorCode::InvalidJson, "Empty JSON-RPC response");
        }

        Json envelope = Json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
        if (envelope.is_discarded() || !envelope.is_object())
        {
            return makeUnexpected(ErrorCode::InvalidJson, "JSON-RPC response must be a valid JSON object");
        }

        const auto verIt = envelope.find("jsonrpc");
        if (verIt == envelope.end() || !verIt->is_string() || verIt->get_ref<const std::string&>() != "2.0")
        {
            return makeUnexpected(ErrorCode::InvalidJson, "JSON-RPC response missing 'jsonrpc': '2.0'");
        }

        auto majorRes = extractOptionalUint32(envelope, "protocolMajor", kDefaultProtocolMajor);
        if (!majorRes)
        {
            return std::unexpected(majorRes.error());
        }
        auto minorRes = extractOptionalUint32(envelope, "protocolMinor", kDefaultProtocolMinor);
        if (!minorRes)
        {
            return std::unexpected(minorRes.error());
        }
        auto idRes = extractIdString(envelope);
        if (!idRes)
        {
            return std::unexpected(idRes.error());
        }

        const auto errIt = envelope.find("error");
        const auto resIt = envelope.find("result");
        const bool hasError  = (errIt != envelope.end() && !errIt->is_null());
        const bool hasResult = (resIt != envelope.end());

        if (hasError && hasResult)
        {
            return makeUnexpected(ErrorCode::InvalidJson, "JSON-RPC response must not contain both 'result' and 'error'");
        }
        if (!hasError && !hasResult)
        {
            return makeUnexpected(ErrorCode::InvalidJson, "JSON-RPC response must contain either 'result' or 'error'");
        }

        RpcResponse resp;
        resp.protocolMajor = *majorRes;
        resp.protocolMinor = *minorRes;
        resp.requestId     = std::move(*idRes);

        if (hasResult)
        {
            resp.ok         = true;
            resp.resultJson = resIt->dump(-1, ' ', false, Json::error_handler_t::strict);
        }
        else
        {
            if (!errIt->is_object())
            {
                return makeUnexpected(ErrorCode::InvalidJson, "JSON-RPC 'error' field must be an object");
            }
            const auto codeIt = errIt->find("code");
            if (codeIt == errIt->end() || !codeIt->is_number_integer())
            {
                return makeUnexpected(ErrorCode::InvalidJson, "JSON-RPC 'error.code' must be an integer");
            }
            resp.ok         = false;
            resp.resultJson.clear();
            resp.error.code = codeIt->get<std::int32_t>();

            if (const auto msgIt = errIt->find("message"); msgIt != errIt->end() && msgIt->is_string())
            {
                resp.error.message = msgIt->get<std::string>();
            }
            if (const auto keyIt = errIt->find("errorKey"); keyIt != errIt->end() && keyIt->is_string())
            {
                resp.error.errorKey = keyIt->get<std::string>();
            }
            if (const auto dataIt = errIt->find("data"); dataIt != errIt->end() && !dataIt->is_null())
            {
                resp.error.dataJson = dataIt->dump(-1, ' ', false, Json::error_handler_t::strict);
            }
        }

        return resp;
    }
    catch (const Json::exception& ex)
    {
        return makeUnexpected(ErrorCode::InvalidJson, ex.what());
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::InvalidJson, "Failed to parse JSON-RPC response");
    }
}

} // namespace Hes::IPC::Rpc

#endif // HES_IPC_HAS_RPC
