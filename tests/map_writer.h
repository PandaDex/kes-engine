#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "map_file.h"

namespace kestest
{
    struct MapWriter
    {
        std::vector<uint8_t> data;

        void Raw(const void* bytes, size_t size)
        {
            const uint8_t* begin = static_cast<const uint8_t*>(bytes);
            data.insert(data.end(), begin, begin + size);
        }
        void U32(uint32_t value) { Raw(&value, sizeof(value)); }
        void I32(int32_t value) { Raw(&value, sizeof(value)); }
        void F32(float value) { Raw(&value, sizeof(value)); }
        void U8(uint8_t value) { Raw(&value, sizeof(value)); }
        void Vec3(float x, float y, float z)
        {
            F32(x);
            F32(y);
            F32(z);
        }
        void Vec3(const Vector3& v) { Vec3(v.x, v.y, v.z); }
        void Guid16(uint8_t seed)
        {
            for (uint8_t i = 0; i < 16; ++i)
                U8(static_cast<uint8_t>(seed + i));
        }
        void Str(const std::string& value)
        {
            U32(static_cast<uint32_t>(value.size()));
            Raw(value.data(), value.size());
        }
        void Chunk(const char* id, const MapWriter& chunk)
        {
            Raw(id, 4);
            U32(static_cast<uint32_t>(chunk.data.size()));
            Raw(chunk.data.data(), chunk.data.size());
        }
        void Header()
        {
            Raw("FORGECMP", 8);
            U32(3);
            U32(0);
        }
    };

    // Positions and sizes are in engine space (meters, Y up), angles in editor degrees.
    class MapBuilder
    {
    public:
        struct Link
        {
            std::string output;
            size_t target = 0;
            std::string input;
            std::string parameter;
            float delay = 0.0f;
            bool once = false;
        };

        struct MapObject
        {
            std::string className;
            std::string name;
            Vector3 position = {};
            Vector3 angles = {};
            Vector3 size = {};
            std::vector<std::pair<std::string, std::string>> keys;
            std::vector<Link> links;
        };

        size_t Add(MapObject object)
        {
            objects.push_back(std::move(object));
            return objects.size() - 1;
        }
        void Connect(size_t source, Link link) { objects[source].links.push_back(std::move(link)); }
        void AddWorldBox(const Vector3& center, const Vector3& size) { worldBoxes.push_back({ center, size }); }

        std::vector<uint8_t> Build() const;

    private:
        static Vector3 ToEditor(const Vector3& v)
        {
            const float s = 1.0f / GetMapUnitScale();
            return { v.x * s, v.z * s, v.y * s };
        }
        static void WriteGuid(MapWriter& out, size_t object)
        {
            out.U32(static_cast<uint32_t>(object) + 1);
            for (uint32_t i = 0; i < 3; ++i)
                out.U32(0x40404040u);
        }
        static void WriteBox(MapWriter& brushes, MapWriter& geometry, int32_t entity, const Vector3& center, const Vector3& size);

        std::vector<MapObject> objects;
        std::vector<std::pair<Vector3, Vector3>> worldBoxes;
    };

    inline void MapBuilder::WriteBox(MapWriter& brushes, MapWriter& geometry, int32_t entity, const Vector3& center, const Vector3& size)
    {
        const Vector3 lo = ToEditor(center - size * 0.5f);
        const Vector3 hi = ToEditor(center + size * 0.5f);
        brushes.I32(entity);
        brushes.Vec3(lo);
        brushes.Vec3(hi);
        brushes.U32(6);
        const std::pair<Vector3, float> planes[] = {
            { { 1.0f, 0.0f, 0.0f }, hi.x },
            { { -1.0f, 0.0f, 0.0f }, -lo.x },
            { { 0.0f, 1.0f, 0.0f }, hi.y },
            { { 0.0f, -1.0f, 0.0f }, -lo.y },
            { { 0.0f, 0.0f, 1.0f }, hi.z },
            { { 0.0f, 0.0f, -1.0f }, -lo.z },
        };
        for (const auto& [normal, distance] : planes)
        {
            brushes.Vec3(normal);
            brushes.F32(distance);
        }

        geometry.I32(entity);
        geometry.U32(0);
        geometry.U32(3);
        geometry.U32(3);
        for (const Vector3& corner : { Vector3{ lo.x, lo.y, hi.z }, Vector3{ hi.x, lo.y, hi.z }, Vector3{ hi.x, hi.y, hi.z } })
        {
            geometry.Vec3(corner);
            geometry.Vec3(0.0f, 0.0f, 1.0f);
            geometry.F32(0.0f);
            geometry.F32(0.0f);
        }
        for (uint32_t i = 0; i < 3; ++i)
            geometry.U32(i);
    }

    inline std::vector<uint8_t> MapBuilder::Build() const
    {
        uint32_t boxes = static_cast<uint32_t>(worldBoxes.size());
        for (const MapObject& object : objects)
            boxes += object.size.x > 0.0f ? 1u : 0u;

        MapWriter geometry, entities, brushes;
        geometry.U32(boxes);
        brushes.U32(boxes);
        for (const auto& [center, size] : worldBoxes)
            WriteBox(brushes, geometry, -1, center, size);

        entities.U32(static_cast<uint32_t>(objects.size()));
        for (size_t i = 0; i < objects.size(); ++i)
        {
            const MapObject& object = objects[i];
            const bool solid = object.size.x > 0.0f;
            entities.Str(object.className);
            entities.Str(object.name);
            WriteGuid(entities, i);
            entities.U8(solid ? 1 : 0);
            entities.Vec3(ToEditor(object.position));
            entities.Vec3(object.angles);
            entities.Vec3(ToEditor(object.position - object.size * 0.5f));
            entities.Vec3(ToEditor(object.position + object.size * 0.5f));
            entities.U32(static_cast<uint32_t>(object.keys.size()));
            for (const auto& [key, value] : object.keys)
            {
                entities.Str(key);
                entities.Str(value);
            }
            entities.U32(static_cast<uint32_t>(object.links.size()));
            for (const Link& link : object.links)
            {
                entities.Str(link.output);
                WriteGuid(entities, link.target);
                entities.Str(link.input);
                entities.Str(link.parameter);
                entities.F32(link.delay);
                entities.U8(link.once ? 1 : 0);
            }
            if (solid)
                WriteBox(brushes, geometry, static_cast<int32_t>(i), {}, object.size);
        }

        MapWriter map;
        map.Header();
        map.Chunk("GEOM", geometry);
        map.Chunk("ENTS", entities);
        map.Chunk("BRSH", brushes);
        return map.data;
    }
}
