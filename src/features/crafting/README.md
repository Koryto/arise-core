# crafting

Crafting at plot stations: recipes, the craft plan and its refusals, per-connection craft state.
Wire format: docs/crafting-wire.md.

- data/crafting_recipe_catalog.{h,cpp} — recipe catalog (design data) and StationQueueSizes (the queue_size of each station definition, design/crafting-station-defs.json)
- data/reward_selection.{h,cpp} — reward container picks, shared by world and plot processing; quantities scale after the pick (docs/crafting.md "Animal husbandry reward selection")
- data/recipe_items.{h,cpp} — RecipeItemCatalog: which recipe a recipe item teaches, and the certification the item asks before it does; may_learn takes that or the recipe's own (#1831) (design/recipe-items.json, tools/re/crafting/recipe_items.py)
- net/station_craft.{h,cpp} — StationCraft: plan (Quantity, every output, the node's tax and its surcharge) and refusals (named by recipe: no output in the export, a cost with no item, a formula quantity; an empty export quantity is 1), retail's reply at a crafting station; the surcharge fills the node treasury
- net/processing_jobs.{h,cpp} — ProcessingJobs: queue, clock-derived status, claim, promotion push at a processing station; a 943 is refused when the station definition's queue_size is full
- net/craft_experience.{h,cpp} — CraftExperience: the XP amounts of a craft and their grant
- net/station_interaction.{h,cpp} — station open/interaction handling
- net/crafting_state.h — per-connection crafting state
- net/known_recipes_replication.h — KnownRecipesReplication: what a client's OwnerInfo holds of the recipe book (PlayerKnownRecipeIds, handle 60); the send is `GameServer::replicate_known_recipes` (net/game_server/recipe_book.inl)
- wire/crafting_station_codec.{h,cpp} — station window codec
- wire/craft_item_state_codec.{h,cpp} — FCraftItemState and the processing RPCs 299/842
- storage/processing_job_store.{h,cpp} — ProcessingJobStore: a character's processing jobs (migrations 17, 18)
- storage/known_recipe_store.h — KnownRecipeStore: a character's recipe book, player.known_recipes (migration 77); the cache and the learn transaction are CharacterPersistence's (`known_recipes`, `known_recipe_companion`)

Learning a recipe (data chain, wire, what is inferred): docs/crafting.md "Learning a recipe".

Which recipes a bench lists is the client's choice, from its own data (docs/crafting.md "Recipe gating"). Jundark's own
gear is all Journeyman, so it lists only at the Artisan buildings' T3 to T5 benches, never at a Marketplace Apprentice
bench: docs/crafting.md "Jundark: a Journeyman region" (the data PROVEN, the client's rule INFERRED).
