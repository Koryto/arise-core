#include "features/nodes/wire/buy_order_codec.h"

#include <stdexcept>

namespace aoc::protocol::emit {

namespace {

// A reader that knows how many bits are left, so a count taken from the wire is bounded by what could follow it.
struct Reader {
    RpcParameterReader in;
    size_t end;
    Reader(const uint8_t* data, size_t bit_count, size_t pos) : in(data, bit_count, pos), end(bit_count) {}
    size_t left() const { return end > in.position() ? end - in.position() : size_t{0}; }
    uint64_t u(int width) { return in.leaf(width); }
    int32_t i32() { return static_cast<int32_t>(in.leaf(32)); }
    int64_t i64() { return static_cast<int64_t>(in.leaf(64)); }
    BuyOrderGuid guid() {
        BuyOrderGuid out{};
        for (auto& word : out) word = static_cast<uint32_t>(in.leaf(32));
        return out;
    }
    // A count of elements of at least `min_bits` each: a count the remaining bits cannot hold is a lie.
    size_t count(int width, size_t min_bits) {
        const auto n = in.leaf(width);
        if (n > left() / min_bits) throw std::invalid_argument("count past the end of the payload");
        return static_cast<size_t>(n);
    }
    size_t count32(size_t min_bits) {
        const auto n = i32();
        if (n < 0 || static_cast<size_t>(n) > left() / min_bits) throw std::invalid_argument("count past the end of the payload");
        return static_cast<size_t>(n);
    }
};

void put_guid(BunchWriter& w, const BuyOrderGuid& guid) {
    for (const auto word : guid) w.write_uint32(word);
}

}  // namespace

std::optional<int64_t> BuyOrderCodec::read_node(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        RpcParameterReader in(data, bit_count, pos);
        const auto node = in.int64();
        if (in.position() != bit_count) return std::nullopt;
        return node ? static_cast<int64_t>(*node) : int64_t{0};
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

BunchWriter BuyOrderCodec::node_parameters(int64_t node) {
    BunchWriter out;
    RpcParameterWriter(out).int64(static_cast<uint64_t>(node));
    return out;
}

// ------------------------------------------------------------------- 298 --
BunchWriter BuyOrderCodec::update_parameters(const BuyOrderUpdateWire& update) {
    BunchWriter out(8192);
    RpcParameterWriter parameters(out);
    parameters.int64(static_cast<uint64_t>(update.node));
    parameters.structure([&](BunchWriter& w) {
        w.write_int32(static_cast<int32_t>(update.commodities.size()));
        for (const auto& commodity : update.commodities) {
            w.write_uint64(commodity.item);
            w.write_uint8(commodity.category);
            w.write_int32(static_cast<int32_t>(commodity.recipes.size()));
            for (const auto& recipe : commodity.recipes) {
                w.write_uint64(recipe.id);
                w.write_uint16(recipe.min_quantity);
                w.write_uint16(recipe.max_quantity);
                w.write_uint8(recipe.min_days);
                w.write_uint8(recipe.max_days);
                w.write_uint16(recipe.min_reward);
                w.write_uint16(recipe.max_reward);
                w.write_int32(recipe.min_cost);
                w.write_int32(recipe.max_cost);
                w.write_uint16(recipe.min_limit);
                w.write_uint16(recipe.max_limit);
                // The requirements' option lists, then their quantities: two arrays, not one of pairs.
                w.write_int32(static_cast<int32_t>(recipe.requirements.size()));
                for (const auto& requirement : recipe.requirements) {
                    w.write_int32(static_cast<int32_t>(requirement.options.size()));
                    for (const auto item : requirement.options) w.write_uint64(item);
                }
                w.write_int32(static_cast<int32_t>(recipe.requirements.size()));
                for (const auto& requirement : recipe.requirements) w.write_int32(requirement.quantity);
            }
        }
        w.write_int32(static_cast<int32_t>(update.orders.size()));
        for (const auto& order : update.orders) {
            put_guid(w, order.id);
            w.write_uint64(order.commodity);
            w.write_uint64(order.recipe);
            w.write_uint64(order.reward);
            w.write_uint64(static_cast<uint64_t>(order.created));
            w.write_int32(static_cast<int32_t>(order.materials.size()));
            for (const auto& material : order.materials) {
                w.write_uint64(material.item);
                w.write_int32(material.quantity);
            }
            w.write_int32(order.limit);
            w.write_int32(order.requested);
            w.write_int32(order.fulfilled);
            w.write_uint64(static_cast<uint64_t>(order.cost));
            w.write_int32(order.reward_quantity);
            w.write_int32(order.remaining);
            w.write_int32(order.expiry);
            w.write_int32(order.unknown);
        }
        w.write_int32(static_cast<int32_t>(update.cooldowns.size()));
        for (const auto& cooldown : update.cooldowns) {
            w.write_uint64(cooldown.key);
            w.write_uint64(cooldown.recipe);
            w.write_int32(static_cast<int32_t>(cooldown.materials.size()));
            for (const auto& [item, end] : cooldown.materials) {
                w.write_uint64(item);
                w.write_uint64(static_cast<uint64_t>(end));
            }
        }
        w.write_int32(update.max_slots);
    });
    // FPlayerBuyOrderContributions: written, then the map and the time flattened.
    if (update.has_contributions) {
        parameters.structure([&](BunchWriter& w) {
            w.write_int32(static_cast<int32_t>(update.contributions.size()));
            for (const auto& entry : update.contributions) {
                put_guid(w, entry.order);
                w.write_int32(entry.units);
            }
            w.write_int32(update.refresh);
        });
    } else {
        parameters.skipped();
    }
    return out;
}

std::optional<BuyOrderUpdateWire> BuyOrderCodec::read_update(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        Reader in(data, bit_count, pos);
        BuyOrderUpdateWire out;
        if (!in.in.present()) return std::nullopt;
        out.node = in.i64();
        if (!in.in.present()) return std::nullopt;
        const auto commodities = in.count32(40);  // u64 + u8 + i32 at least
        out.commodities.resize(commodities);
        for (auto& commodity : out.commodities) {
            commodity.item = in.u(64);
            commodity.category = static_cast<uint8_t>(in.u(8));
            commodity.recipes.resize(in.count32(64 + 16 * 2 + 8 * 2 + 16 * 2 + 32 * 2 + 16 * 2 + 64));
            for (auto& recipe : commodity.recipes) {
                recipe.id = in.u(64);
                recipe.min_quantity = static_cast<uint16_t>(in.u(16));
                recipe.max_quantity = static_cast<uint16_t>(in.u(16));
                recipe.min_days = static_cast<uint8_t>(in.u(8));
                recipe.max_days = static_cast<uint8_t>(in.u(8));
                recipe.min_reward = static_cast<uint16_t>(in.u(16));
                recipe.max_reward = static_cast<uint16_t>(in.u(16));
                recipe.min_cost = in.i32();
                recipe.max_cost = in.i32();
                recipe.min_limit = static_cast<uint16_t>(in.u(16));
                recipe.max_limit = static_cast<uint16_t>(in.u(16));
                recipe.requirements.resize(in.count32(32));
                for (auto& requirement : recipe.requirements) {
                    requirement.options.resize(in.count32(64));
                    for (auto& item : requirement.options) item = in.u(64);
                }
                if (in.count32(32) != recipe.requirements.size()) return std::nullopt;
                for (auto& requirement : recipe.requirements) requirement.quantity = in.i32();
            }
        }
        out.orders.resize(in.count32(128 + 64 * 4 + 32 + 32 * 3 + 64 + 32 * 4));
        for (auto& order : out.orders) {
            order.id = in.guid();
            order.commodity = in.u(64);
            order.recipe = in.u(64);
            order.reward = in.u(64);
            order.created = in.i64();
            order.materials.resize(in.count32(96));
            for (auto& material : order.materials) {
                material.item = in.u(64);
                material.quantity = in.i32();
            }
            order.limit = in.i32();
            order.requested = in.i32();
            order.fulfilled = in.i32();
            order.cost = in.i64();
            order.reward_quantity = in.i32();
            order.remaining = in.i32();
            order.expiry = in.i32();
            order.unknown = in.i32();
        }
        out.cooldowns.resize(in.count32(160));
        for (auto& cooldown : out.cooldowns) {
            cooldown.key = in.u(64);
            cooldown.recipe = in.u(64);
            cooldown.materials.resize(in.count32(128));
            for (auto& [item, end] : cooldown.materials) {
                item = in.u(64);
                end = in.i64();
            }
        }
        out.max_slots = in.i32();
        out.has_contributions = in.in.present();
        if (out.has_contributions) {
            out.contributions.resize(in.count32(160));
            for (auto& entry : out.contributions) {
                entry.order = in.guid();
                entry.units = in.i32();
            }
            out.refresh = in.i32();
        }
        if (in.in.position() != bit_count) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// ------------------------------------------------------------------- 387 --
BunchWriter BuyOrderCodec::add_order_parameters(const BuyOrderRequestWire& request) {
    if (request.materials.size() > 0xFFFF) throw std::invalid_argument("Too many materials for one buy order");
    BunchWriter out;
    RpcParameterWriter(out).structure([&](BunchWriter& w) {
        w.write_uint64(static_cast<uint64_t>(request.created));
        w.write_uint64(request.commodity);
        w.write_uint64(request.recipe);
        w.write_uint64(request.reward);
        w.write_uint16(static_cast<uint16_t>(request.materials.size()));  // a TArray inside a struct: a raw u16 count
        for (const auto& material : request.materials) {
            w.write_uint64(material.item);
            w.write_uint32(static_cast<uint32_t>(material.quantity));
        }
        w.write_int32(request.limit);
        w.write_uint8(request.times_increased);
        w.write_int32(request.fulfilled);
        w.write_int32(request.requested);
        w.write_uint64(static_cast<uint64_t>(request.cost));
        w.write_int32(request.reward_quantity);
        w.write_int32(request.remaining);
        w.write_int32(request.expiry);
    });
    return out;
}

std::optional<BuyOrderRequestWire> BuyOrderCodec::read_add_order(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        Reader in(data, bit_count, pos);
        BuyOrderRequestWire out;
        if (!in.in.present()) return std::nullopt;
        out.created = in.i64();
        out.commodity = in.u(64);
        out.recipe = in.u(64);
        out.reward = in.u(64);
        const auto materials = in.count(16, 96);
        if (materials > kMaxMaterials) return std::nullopt;
        out.materials.resize(materials);
        for (auto& material : out.materials) {
            material.item = in.u(64);
            material.quantity = static_cast<int32_t>(in.u(32));
        }
        out.limit = in.i32();
        out.times_increased = static_cast<uint8_t>(in.u(8));
        out.fulfilled = in.i32();
        out.requested = in.i32();
        out.cost = in.i64();
        out.reward_quantity = in.i32();
        out.remaining = in.i32();
        out.expiry = in.i32();
        if (in.in.position() != bit_count) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// ------------------------------------------------------------------- 521 --
void BuyOrderCodec::write_combo(BunchWriter& w, const BuyOrderFulfilWire& request) {
    RpcParameterWriter(w).structure([&](BunchWriter& c) {
        c.write_uint16(static_cast<uint16_t>(request.items.size()));
        for (const auto& item : request.items) {
            put_guid(c, item.instance);
            c.write_int32(item.quantity);
            c.write_bits(item.location, 5);
        }
        c.write_int32(request.original);
        c.write_int32(request.adjusted);
        put_guid(c, request.transaction);
    });
}

BunchWriter BuyOrderCodec::fulfil_parameters(const BuyOrderFulfilWire& request) {
    if (request.items.size() > 0xFFFF) throw std::invalid_argument("Too many stacks for one fulfilment");
    BunchWriter out;
    RpcParameterWriter parameters(out);
    parameters.int64(static_cast<uint64_t>(request.node));
    parameters.structure([&](BunchWriter& w) { put_guid(w, request.order); });
    write_combo(out, request);
    return out;
}

std::optional<BuyOrderFulfilWire> BuyOrderCodec::read_fulfil(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        Reader in(data, bit_count, pos);
        BuyOrderFulfilWire out;
        if (!in.in.present()) return std::nullopt;
        out.node = in.i64();
        if (!in.in.present()) return std::nullopt;
        out.order = in.guid();
        if (!in.in.present()) return std::nullopt;
        const auto items = in.count(16, 128 + 32 + 5);
        if (items > kMaxItems) return std::nullopt;
        out.items.resize(items);
        for (auto& item : out.items) {
            item.instance = in.guid();
            item.quantity = in.i32();
            item.location = static_cast<uint8_t>(in.u(5));
        }
        out.original = in.i32();
        out.adjusted = in.i32();
        out.transaction = in.guid();
        if (in.in.position() != bit_count) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

BunchWriter BuyOrderCodec::rejection_parameters(const BuyOrderGuid& order, const BuyOrderFulfilWire& request) {
    BunchWriter out;
    RpcParameterWriter(out).structure([&](BunchWriter& w) { put_guid(w, order); });
    write_combo(out, request);
    return out;
}

}  // namespace aoc::protocol::emit
