#import <Foundation/Foundation.h>

#include "common/json_bridge.h"

#include <stdexcept>

namespace project {

namespace {

JsonValue fromNSObject(id object) {
    if (object == nil || object == [NSNull null]) {
        return JsonValue();
    }
    if ([object isKindOfClass:[NSNumber class]]) {
        const char* type = [static_cast<NSNumber*>(object) objCType];
        if (type != nullptr && type[0] == 'c') {
            return JsonValue(static_cast<bool>([static_cast<NSNumber*>(object) boolValue]));
        }
        return JsonValue([static_cast<NSNumber*>(object) doubleValue]);
    }
    if ([object isKindOfClass:[NSString class]]) {
        return JsonValue(std::string([static_cast<NSString*>(object) UTF8String]));
    }
    if ([object isKindOfClass:[NSArray class]]) {
        JsonValue::Array array;
        for (id item in static_cast<NSArray*>(object)) {
            array.push_back(fromNSObject(item));
        }
        return JsonValue(std::move(array));
    }
    if ([object isKindOfClass:[NSDictionary class]]) {
        JsonValue::Object objectValue;
        for (id key in static_cast<NSDictionary*>(object)) {
            NSString* stringKey = static_cast<NSString*>(key);
            objectValue[std::string([stringKey UTF8String])] = fromNSObject([static_cast<NSDictionary*>(object) objectForKey:key]);
        }
        return JsonValue(std::move(objectValue));
    }
    throw std::runtime_error("Unsupported Foundation JSON type");
}

id toNSObject(const JsonValue& value) {
    switch (value.type()) {
        case JsonValue::Type::Null:
            return [NSNull null];
        case JsonValue::Type::Bool:
            return [NSNumber numberWithBool:value.asBool()];
        case JsonValue::Type::Number:
            return [NSNumber numberWithDouble:value.asNumber()];
        case JsonValue::Type::String:
            return [NSString stringWithUTF8String:value.asString().c_str()];
        case JsonValue::Type::Array: {
            NSMutableArray* array = [NSMutableArray array];
            for (const auto& item : value.asArray()) {
                [array addObject:toNSObject(item)];
            }
            return array;
        }
        case JsonValue::Type::Object: {
            NSMutableDictionary* dictionary = [NSMutableDictionary dictionary];
            for (const auto& [key, item] : value.asObject()) {
                NSString* nsKey = [NSString stringWithUTF8String:key.c_str()];
                [dictionary setObject:toNSObject(item) forKey:nsKey];
            }
            return dictionary;
        }
    }
    return [NSNull null];
}

}  // namespace

JsonValue readJsonFile(const std::string& path) {
    @autoreleasepool {
        NSString* nsPath = [NSString stringWithUTF8String:path.c_str()];
        NSData* data = [NSData dataWithContentsOfFile:nsPath];
        if (data == nil) {
            throw std::runtime_error("Unable to read JSON file: " + path);
        }
        NSError* error = nil;
        id object = [NSJSONSerialization JSONObjectWithData:data options:0 error:&error];
        if (object == nil || error != nil) {
            throw std::runtime_error("Unable to parse JSON file: " + path);
        }
        return fromNSObject(object);
    }
}

void writeJsonFile(const std::string& path, const JsonValue& value) {
    @autoreleasepool {
        id object = toNSObject(value);
        NSError* error = nil;
        NSData* data = [NSJSONSerialization dataWithJSONObject:object options:NSJSONWritingPrettyPrinted error:&error];
        if (data == nil || error != nil) {
            throw std::runtime_error("Unable to serialize JSON file: " + path);
        }
        NSString* nsPath = [NSString stringWithUTF8String:path.c_str()];
        if (![data writeToFile:nsPath atomically:YES]) {
            throw std::runtime_error("Unable to write JSON file: " + path);
        }
    }
}

}  // namespace project
