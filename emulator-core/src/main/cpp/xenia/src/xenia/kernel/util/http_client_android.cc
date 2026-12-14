/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/util/http_client_android.h"

#include <atomic>
#include <cstring>
#include <mutex>

#include "xenia/base/logging.h"
#include "xenia/base/string.h"

#if defined(__ANDROID__)
extern JavaVM* g_jvm;
#endif

namespace xe {
namespace kernel {

response_data ToResponseData(const HttpResponse& res) {
  response_data out = {};
  out.http_code = static_cast<uint64_t>(res.status_code > 0 ? res.status_code : 0);
  if (!res.body.empty()) {
    out.backing = std::make_shared<std::vector<uint8_t>>(res.body.size() + 1);
    std::memcpy(out.backing->data(), res.body.data(), res.body.size());
    (*out.backing)[res.body.size()] = '\0';
    out.response = reinterpret_cast<char*>(out.backing->data());
    out.size = res.body.size();
  }
  return out;
}

#if defined(__ANDROID__)

namespace {

class ScopedJniEnv {
 public:
  ScopedJniEnv() {
    if (!g_jvm) {
      return;
    }
    const jint rc =
        g_jvm->GetEnv(reinterpret_cast<void**>(&env_), JNI_VERSION_1_6);
    if (rc == JNI_EDETACHED) {
      if (g_jvm->AttachCurrentThread(&env_, nullptr) == JNI_OK) {
        attached_ = true;
      } else {
        env_ = nullptr;
      }
    } else if (rc != JNI_OK) {
      env_ = nullptr;
    }
  }

  ~ScopedJniEnv() {
    if (attached_ && g_jvm) {
      g_jvm->DetachCurrentThread();
    }
  }

  JNIEnv* get() const { return env_; }
  explicit operator bool() const { return env_ != nullptr; }

 private:
  JNIEnv* env_ = nullptr;
  bool attached_ = false;
};

struct BridgeJniCache {
  std::mutex init_mutex;
  std::atomic<bool> initialized{false};
  jclass bridge_cls = nullptr;
  jclass response_cls = nullptr;
  jclass string_cls = nullptr;
  jmethodID mid_get = nullptr;
  jmethodID mid_post_json = nullptr;
  jmethodID mid_post_binary = nullptr;
  jmethodID mid_delete = nullptr;
  jmethodID mid_heartbeat = nullptr;
  jmethodID mid_get_multi = nullptr;
  jmethodID mid_cancel_all = nullptr;
  jfieldID fid_status_code = nullptr;
  jfieldID fid_body = nullptr;
  jfieldID fid_error = nullptr;
};

BridgeJniCache& GetBridgeCache() {
  static BridgeJniCache cache;
  return cache;
}

bool ClearException(JNIEnv* env) {
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    return true;
  }
  return false;
}

jstring StdStringToJString(JNIEnv* env, const std::string& str) {
  std::u16string u16 = xe::to_utf16(str);
  return env->NewString(reinterpret_cast<const jchar*>(u16.data()),
                        static_cast<jsize>(u16.size()));
}

std::string JStringToStdString(JNIEnv* env, jstring jstr) {
  if (!jstr) {
    return {};
  }
  const jchar* chars = env->GetStringChars(jstr, nullptr);
  const jsize len = env->GetStringLength(jstr);
  if (!chars) {
    ClearException(env);
    return {};
  }
  std::string out = xe::to_utf8(
      std::u16string_view(reinterpret_cast<const char16_t*>(chars),
                          static_cast<size_t>(len)));
  env->ReleaseStringChars(jstr, chars);
  return out;
}

bool EnsureBridgeInit(JNIEnv* env) {
  auto& cache = GetBridgeCache();
  if (cache.initialized.load(std::memory_order_acquire)) {
    return true;
  }
  if (!env) {
    return false;
  }
  HttpClient::InitJni(env);
  return cache.initialized.load(std::memory_order_acquire);
}

HttpResponse ParseJavaHttpResponse(JNIEnv* env, jobject jresp) {
  HttpResponse res;
  auto& cache = GetBridgeCache();
  if (!jresp) {
    res.error = "Null HttpResponse from XLiveHttpBridge";
    return res;
  }

  res.status_code = env->GetIntField(jresp, cache.fid_status_code);
  auto jbody =
      static_cast<jbyteArray>(env->GetObjectField(jresp, cache.fid_body));
  if (jbody) {
    const jsize len = env->GetArrayLength(jbody);
    if (len > 0) {
      res.body.resize(static_cast<size_t>(len));
      env->GetByteArrayRegion(jbody, 0, len,
                              reinterpret_cast<jbyte*>(res.body.data()));
    }
    env->DeleteLocalRef(jbody);
  }

  auto jerr = static_cast<jstring>(env->GetObjectField(jresp, cache.fid_error));
  if (jerr) {
    res.error = JStringToStdString(env, jerr);
    env->DeleteLocalRef(jerr);
  }

  ClearException(env);
  return res;
}

}  // namespace

void HttpClient::InitJni(JNIEnv* env) {
  if (!env) {
    return;
  }
  auto& cache = GetBridgeCache();
  std::lock_guard<std::mutex> lock(cache.init_mutex);
  if (cache.initialized.load(std::memory_order_relaxed)) {
    return;
  }

  jclass local_bridge = env->FindClass("xendroid/emulator/XLiveHttpBridge");
  jclass local_resp = env->FindClass("xendroid/emulator/HttpResponse");
  jclass local_str = env->FindClass("java/lang/String");
  if (!local_bridge || !local_resp || !local_str || ClearException(env)) {
    if (local_bridge) env->DeleteLocalRef(local_bridge);
    if (local_resp) env->DeleteLocalRef(local_resp);
    if (local_str) env->DeleteLocalRef(local_str);
    XELOGE("HttpClient::InitJni: failed to resolve XLiveHttpBridge classes");
    return;
  }

  cache.bridge_cls = static_cast<jclass>(env->NewGlobalRef(local_bridge));
  cache.response_cls = static_cast<jclass>(env->NewGlobalRef(local_resp));
  cache.string_cls = static_cast<jclass>(env->NewGlobalRef(local_str));
  env->DeleteLocalRef(local_bridge);
  env->DeleteLocalRef(local_resp);
  env->DeleteLocalRef(local_str);

  if (!cache.bridge_cls || !cache.response_cls || !cache.string_cls) {
    if (cache.bridge_cls) {
      env->DeleteGlobalRef(cache.bridge_cls);
      cache.bridge_cls = nullptr;
    }
    if (cache.response_cls) {
      env->DeleteGlobalRef(cache.response_cls);
      cache.response_cls = nullptr;
    }
    if (cache.string_cls) {
      env->DeleteGlobalRef(cache.string_cls);
      cache.string_cls = nullptr;
    }
    XELOGE("HttpClient::InitJni: failed to create GlobalRefs");
    return;
  }

  cache.mid_get = env->GetStaticMethodID(
      cache.bridge_cls, "get",
      "(Ljava/lang/String;I)Lxendroid/emulator/HttpResponse;");
  cache.mid_post_json = env->GetStaticMethodID(
      cache.bridge_cls, "postJson",
      "(Ljava/lang/String;Ljava/lang/String;)Lxendroid/emulator/HttpResponse;");
  cache.mid_post_binary = env->GetStaticMethodID(
      cache.bridge_cls, "postBinary",
      "(Ljava/lang/String;[B)Lxendroid/emulator/HttpResponse;");
  cache.mid_delete = env->GetStaticMethodID(
      cache.bridge_cls, "delete",
      "(Ljava/lang/String;)Lxendroid/emulator/HttpResponse;");
  cache.mid_heartbeat = env->GetStaticMethodID(cache.bridge_cls, "heartbeat",
                                               "(Ljava/lang/String;)Z");
  cache.mid_get_multi = env->GetStaticMethodID(
      cache.bridge_cls, "getMulti",
      "([Ljava/lang/String;I)[Lxendroid/emulator/HttpResponse;");
  cache.mid_cancel_all =
      env->GetStaticMethodID(cache.bridge_cls, "cancelAll", "()V");

  cache.fid_status_code = env->GetFieldID(cache.response_cls, "statusCode", "I");
  cache.fid_body = env->GetFieldID(cache.response_cls, "body", "[B");
  cache.fid_error =
      env->GetFieldID(cache.response_cls, "error", "Ljava/lang/String;");

  if (ClearException(env) || !cache.mid_get || !cache.mid_post_json ||
      !cache.mid_post_binary || !cache.mid_delete || !cache.mid_heartbeat ||
      !cache.mid_get_multi || !cache.mid_cancel_all || !cache.fid_status_code ||
      !cache.fid_body || !cache.fid_error) {
    env->DeleteGlobalRef(cache.bridge_cls);
    env->DeleteGlobalRef(cache.response_cls);
    env->DeleteGlobalRef(cache.string_cls);
    cache.bridge_cls = nullptr;
    cache.response_cls = nullptr;
    cache.string_cls = nullptr;
    XELOGE("HttpClient::InitJni: failed to resolve XLiveHttpBridge members");
    return;
  }

  cache.initialized.store(true, std::memory_order_release);
}

HttpResponse HttpClient::Get(const std::string& url, uint32_t timeout_sec) {
  HttpResponse res;
  ScopedJniEnv jni;
  if (!jni || !EnsureBridgeInit(jni.get())) {
    res.error = "JNI environment unavailable";
    return res;
  }
  JNIEnv* env = jni.get();
  auto& cache = GetBridgeCache();

  jstring jurl = StdStringToJString(env, url);
  if (!jurl) {
    ClearException(env);
    res.error = "Failed to allocate URL string";
    return res;
  }

  jobject jresp = env->CallStaticObjectMethod(
      cache.bridge_cls, cache.mid_get, jurl, static_cast<jint>(timeout_sec));
  env->DeleteLocalRef(jurl);
  if (ClearException(env)) {
    if (jresp) env->DeleteLocalRef(jresp);
    res.error = "Java exception in XLiveHttpBridge.get";
    return res;
  }

  res = ParseJavaHttpResponse(env, jresp);
  if (jresp) {
    env->DeleteLocalRef(jresp);
  }
  return res;
}

HttpResponse HttpClient::PostJson(const std::string& url,
                                  const std::string& json_body) {
  HttpResponse res;
  ScopedJniEnv jni;
  if (!jni || !EnsureBridgeInit(jni.get())) {
    res.error = "JNI environment unavailable";
    return res;
  }
  JNIEnv* env = jni.get();
  auto& cache = GetBridgeCache();

  jstring jurl = StdStringToJString(env, url);
  jstring jbody = StdStringToJString(env, json_body);
  if (!jurl || !jbody) {
    if (jurl) env->DeleteLocalRef(jurl);
    if (jbody) env->DeleteLocalRef(jbody);
    ClearException(env);
    res.error = "Failed to allocate JNI strings";
    return res;
  }

  jobject jresp = env->CallStaticObjectMethod(cache.bridge_cls,
                                              cache.mid_post_json, jurl, jbody);
  env->DeleteLocalRef(jurl);
  env->DeleteLocalRef(jbody);
  if (ClearException(env)) {
    if (jresp) env->DeleteLocalRef(jresp);
    res.error = "Java exception in XLiveHttpBridge.postJson";
    return res;
  }

  res = ParseJavaHttpResponse(env, jresp);
  if (jresp) {
    env->DeleteLocalRef(jresp);
  }
  return res;
}

HttpResponse HttpClient::PostBinary(const std::string& url, const uint8_t* data,
                                    size_t size) {
  HttpResponse res;
  ScopedJniEnv jni;
  if (!jni || !EnsureBridgeInit(jni.get())) {
    res.error = "JNI environment unavailable";
    return res;
  }
  JNIEnv* env = jni.get();
  auto& cache = GetBridgeCache();

  jstring jurl = StdStringToJString(env, url);
  jbyteArray jdata = env->NewByteArray(static_cast<jsize>(size));
  if (!jurl || !jdata) {
    if (jurl) env->DeleteLocalRef(jurl);
    if (jdata) env->DeleteLocalRef(jdata);
    ClearException(env);
    res.error = "Failed to allocate JNI binary buffer";
    return res;
  }
  if (size > 0 && data) {
    env->SetByteArrayRegion(jdata, 0, static_cast<jsize>(size),
                            reinterpret_cast<const jbyte*>(data));
  }

  jobject jresp = env->CallStaticObjectMethod(
      cache.bridge_cls, cache.mid_post_binary, jurl, jdata);
  env->DeleteLocalRef(jurl);
  env->DeleteLocalRef(jdata);
  if (ClearException(env)) {
    if (jresp) env->DeleteLocalRef(jresp);
    res.error = "Java exception in XLiveHttpBridge.postBinary";
    return res;
  }

  res = ParseJavaHttpResponse(env, jresp);
  if (jresp) {
    env->DeleteLocalRef(jresp);
  }
  return res;
}

HttpResponse HttpClient::Delete(const std::string& url) {
  HttpResponse res;
  ScopedJniEnv jni;
  if (!jni || !EnsureBridgeInit(jni.get())) {
    res.error = "JNI environment unavailable";
    return res;
  }
  JNIEnv* env = jni.get();
  auto& cache = GetBridgeCache();

  jstring jurl = StdStringToJString(env, url);
  if (!jurl) {
    ClearException(env);
    res.error = "Failed to allocate URL string";
    return res;
  }

  jobject jresp =
      env->CallStaticObjectMethod(cache.bridge_cls, cache.mid_delete, jurl);
  env->DeleteLocalRef(jurl);
  if (ClearException(env)) {
    if (jresp) env->DeleteLocalRef(jresp);
    res.error = "Java exception in XLiveHttpBridge.delete";
    return res;
  }

  res = ParseJavaHttpResponse(env, jresp);
  if (jresp) {
    env->DeleteLocalRef(jresp);
  }
  return res;
}

bool HttpClient::Heartbeat(const std::string& url) {
  ScopedJniEnv jni;
  if (!jni || !EnsureBridgeInit(jni.get())) {
    return false;
  }
  JNIEnv* env = jni.get();
  auto& cache = GetBridgeCache();

  jstring jurl = StdStringToJString(env, url);
  if (!jurl) {
    ClearException(env);
    return false;
  }

  jboolean ok =
      env->CallStaticBooleanMethod(cache.bridge_cls, cache.mid_heartbeat, jurl);
  env->DeleteLocalRef(jurl);
  if (ClearException(env)) {
    return false;
  }
  return ok == JNI_TRUE;
}

std::vector<HttpResponse> HttpClient::GetMulti(
    const std::vector<std::string>& urls, uint32_t per_request_timeout_sec) {
  std::vector<HttpResponse> out(urls.size());
  if (urls.empty()) {
    return out;
  }
  ScopedJniEnv jni;
  if (!jni || !EnsureBridgeInit(jni.get())) {
    for (auto& r : out) {
      r.error = "JNI environment unavailable";
    }
    return out;
  }
  JNIEnv* env = jni.get();
  auto& cache = GetBridgeCache();

  jobjectArray jurls =
      env->NewObjectArray(static_cast<jsize>(urls.size()), cache.string_cls,
                          nullptr);
  if (!jurls) {
    ClearException(env);
    return out;
  }
  for (size_t i = 0; i < urls.size(); ++i) {
    jstring jurl = StdStringToJString(env, urls[i]);
    if (jurl) {
      env->SetObjectArrayElement(jurls, static_cast<jsize>(i), jurl);
      env->DeleteLocalRef(jurl);
    }
  }

  auto jresps = static_cast<jobjectArray>(env->CallStaticObjectMethod(
      cache.bridge_cls, cache.mid_get_multi, jurls,
      static_cast<jint>(per_request_timeout_sec)));
  env->DeleteLocalRef(jurls);
  if (ClearException(env) || !jresps) {
    if (jresps) env->DeleteLocalRef(jresps);
    return out;
  }

  const jsize len = env->GetArrayLength(jresps);
  const size_t count = std::min<size_t>(urls.size(), static_cast<size_t>(len));
  for (size_t i = 0; i < count; ++i) {
    const bool pushed = (env->PushLocalFrame(16) == JNI_OK);
    if (!pushed) {
      ClearException(env);
    }
    jobject jresp = env->GetObjectArrayElement(jresps, static_cast<jsize>(i));
    if (ClearException(env)) {
      if (jresp) env->DeleteLocalRef(jresp);
      if (pushed) env->PopLocalFrame(nullptr);
      continue;
    }
    out[i] = ParseJavaHttpResponse(env, jresp);
    if (pushed) {
      env->PopLocalFrame(nullptr);
    } else if (jresp) {
      env->DeleteLocalRef(jresp);
    }
  }
  env->DeleteLocalRef(jresps);
  return out;
}

void HttpClient::CancelAll() {
  ScopedJniEnv jni;
  if (!jni || !EnsureBridgeInit(jni.get())) {
    return;
  }
  auto& cache = GetBridgeCache();
  jni.get()->CallStaticVoidMethod(cache.bridge_cls, cache.mid_cancel_all);
  ClearException(jni.get());
}

#else

HttpResponse HttpClient::Get(const std::string&, uint32_t) {
  return {0, {}, "HttpClient unavailable on non-Android host"};
}

HttpResponse HttpClient::PostJson(const std::string&, const std::string&) {
  return {0, {}, "HttpClient unavailable on non-Android host"};
}

HttpResponse HttpClient::PostBinary(const std::string&, const uint8_t*, size_t) {
  return {0, {}, "HttpClient unavailable on non-Android host"};
}

HttpResponse HttpClient::Delete(const std::string&) {
  return {0, {}, "HttpClient unavailable on non-Android host"};
}

bool HttpClient::Heartbeat(const std::string&) { return false; }

void HttpClient::CancelAll() {}

std::vector<HttpResponse> HttpClient::GetMulti(
    const std::vector<std::string>& urls, uint32_t) {
  return std::vector<HttpResponse>(urls.size());
}

#endif

}  // namespace kernel
}  // namespace xe
