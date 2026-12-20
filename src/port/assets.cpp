// Assets built after loading: the character part table.

#include "game_functions.h"
#include "game_globals.h"
#include "lifetime.h"
#include "sdk.h"

namespace mm
{
    // The 81 character part models (the table at charParts, filled from CHAR.A3D) each hold 13 groups of `groupSize`
    // meshes in their mesh table. A group whose first mesh has fewer than 4 vertices (CHAR.A3D's placeholders are one
    // triangle) is overwritten with another group of the model: the second group (group 1 takes the first). The second
    // mesh after the groups takes the first one after them when it is a placeholder too. Then each animation whose
    // first track has a single key is replaced by animation 7, and tracks 2, 3, 7, 10, 13 and 16 of every animation
    // lose their keys.
    void CityAssets_BuildCharParts()
    {
        for (uint32_t slot = 0; slot < 81; ++slot)
        {
            const GuestPtr<A3DObject> model = globals::charParts[slot];
            const int32_t per = model.as<CharPartModel>()->groupSize;
            const GuestPtr<A3DModel> data = model->model;
            int32_t first = 0;
            for (int group = 0; group < 13; ++group, first += per)
            {
                const GuestPtr<A3DMesh> mesh{data->meshes[first]};
                if (static_cast<int32_t>(mesh->vertexCount) >= 4)
                    continue;
                for (int32_t k = 0; k < per; ++k)
                {
                    const GuestPtr<uint32_t> meshes = data->meshes;
                    const int32_t from = group == 1 ? k : per + k;
                    meshes[first + k] = meshes[from];
                }
            }
            const GuestPtr<uint32_t> end = data->meshes + 13 * per; // the mesh after the last group
            if (static_cast<int32_t>(GuestPtr<A3DMesh>{end[1]}->vertexCount) < 4)
                end[1] = end[0];

            const GuestPtr<uint32_t> animations = model->animations;
            const int32_t animationCount = model->model->animationCount;
            for (int32_t i = 0; i < animationCount; ++i)
            {
                GuestPtr<A3DTrack> track{animations[i]};
                if (track->keyCount == 1)
                    animations[i] = animations[7];
                const int32_t trackCount = model->trackCount;
                for (int32_t r = 0; r < trackCount; ++r, ++track)
                    if (r == 2 || r == 3 || r == 7 || r == 10 || r == 13 || r == 16)
                        track->keyCount = 0;
            }
        }
    }

    PORT_FN(CityAssets_BuildCharParts);

    // Reads the three MYHOME model files (DATA\BIN\MYHOME_*.A3L, sizes at myHomeSizes) one per round of three steps, a call
    // each: 0 allocates the block, opens, queues the read and the close; 1 waits for the close's request to be done; 2 moves
    // on to the next file, and after the third the whole load counts as done.
    void CityAssets_LoadMyHome()
    {
        const int32_t state = globals::myHomeLoadState;
        if (state == 2)
        {
            ++globals::myHomeLoadIndex;
            if (globals::myHomeLoadIndex < 3)
            {
                globals::myHomeLoadState = 0;
            }
            else
            {
                globals::myHomeLoadState = 0;
                globals::myHomeLoadIndex = 0;
                ++globals::myHomeLoadsDone;
            }
        }
        else if (state == 1)
        {
            if (FileQueue_IsDone(globals::myHomeFile, globals::myHomeRequest) != 0)
                ++globals::myHomeLoadState;
        }
        else if (state == 0)
        {
            const int32_t index = globals::myHomeLoadIndex;
            const GuestPtr<void> block = sdk::malloc(globals::myHomeSizes[index]);
            globals::myHomeBlocks[globals::myHomeLoadIndex] = block;
            const GuestPtr<GameFile> file = globals::myHomeFile;
            File_Open(file, globals::kMyHomePaths + index * 32);
            const int32_t current = globals::myHomeLoadIndex;
            File_Read(file, globals::myHomeBlocks[current], 1, globals::myHomeSizes[current], 0);
            globals::myHomeRequest = File_Close(file);
            ++globals::myHomeLoadState;
            ++globals::myHomeReads;
        }
    }

    PORT_FN(CityAssets_LoadMyHome);

    namespace
    {
        void assetStepOn()
        {
            ++globals::assetLoadStep;
        }

        // The first step of a list load: the shared file opens `path` and the request is kept.
        void assetOpenFile(GuestPtr<char> path)
        {
            globals::assetLoadRequest = File_Open(globals::assetLoadFile, path);
            assetStepOn();
        }

        // Whether the request queued last (the open or the close) is finished.
        bool assetRequestDone()
        {
            return FileQueue_IsDone(globals::assetLoadFile, globals::assetLoadRequest) != 0;
        }

        // The step that closes the file; the request is kept.
        void assetCloseFile()
        {
            globals::assetLoadRequest = File_Close(globals::assetLoadFile);
            assetStepOn();
        }

        // The last step: back to the first step and file for the next load, and this load counts as done.
        void assetLoadDone()
        {
            const int32_t done = globals::assetLoadsDone;
            globals::assetLoadStep = 0;
            globals::assetLoadIndex = 0;
            globals::assetLoadsDone = done + 1;
        }

        // OBJECT.A3D and CHAROBJ.A3D load the same way: a model is made for each entry of the table (by `constructor`, null when
        // there is no memory) and filled from the file one per call. A result of 1 means it is complete and the next model is made, -1
        // that the file has no more, and the load goes on to closing the file.
        void loadModelList(GuestPtr<char> path, GuestPtr<GuestPtr<A3DObject>> models, GuestPtr<A3DObject> (*constructor)(GuestPtr<A3DObject>))
        {
            switch (globals::assetLoadStep)
            {
            case 0:
                models[globals::assetLoadIndex] = lifetime::create(constructor);
                assetOpenFile(path);
                break;
            case 1:
                if (assetRequestDone())
                    assetStepOn();
                break;
            case 2:
            {
                const int result = A3DObject_LoadAsync(models[globals::assetLoadIndex], globals::assetLoadFile, 1);
                if (result == 1)
                {
                    ++globals::assetLoadIndex;
                    models[globals::assetLoadIndex] = lifetime::create(constructor);
                    ++globals::assetLoadCount;
                }
                else if (result == -1)
                {
                    assetStepOn();
                    ++globals::assetLoadCount;
                }
                break;
            }
            case 3:
                assetCloseFile();
                break;
            case 4:
                if (assetRequestDone())
                    assetLoadDone();
                break;
            default:
                break;
            }
        }
    }

    namespace
    {
        // A character part's model: the model's struct and 0x10 bytes more.
        GuestPtr<A3DObject> newCharPartModel() { return lifetime::createSized(0x70, CharPartModel_ctor); }
    }

    // Loads DATA\A3D\CHAR.A3D: 81 character part models into the table at charParts (the model being filled is kept in assetLoadModel;
    // the call for the last file index passes a flag that keeps the frame count). The steps: 0 make the first model and open the
    // file, 1 wait for the open, 2 load the models, 3 close, 4 wait for the close; then the part table is built.
    void CityAssets_LoadChars()
    {
        switch (globals::assetLoadStep)
        {
        case 0:
            globals::assetLoadModel = newCharPartModel();
            assetOpenFile(globals::kPathCharA3d);
            break;
        case 1:
            if (assetRequestDone())
                assetStepOn();
            break;
        case 2:
        {
            const int result = CharPartModel_LoadAsync(globals::assetLoadModel, globals::assetLoadFile,
                                                       globals::assetLoadIndex == 0x52 ? 1 : 0);
            if (result == 1)
            {
                globals::charParts[globals::assetLoadIndex] = globals::assetLoadModel.get();
                ++globals::assetLoadIndex;
                globals::assetLoadModel = newCharPartModel();
                ++globals::assetLoadCount;
            }
            else if (result == -1)
            {
                globals::charParts[globals::assetLoadIndex] = globals::assetLoadModel.get();
                assetStepOn();
                ++globals::assetLoadCount;
            }
            break;
        }
        case 3:
            assetCloseFile();
            break;
        case 4:
            if (assetRequestDone())
            {
                assetLoadDone();
                CityAssets_BuildCharParts();
            }
            break;
        default:
            break;
        }
    }

    PORT_FN(CityAssets_LoadChars);

    // Loads DATA\A3D\CHAROBJ.A3D into the table at charObjectModels (models of 0x60 bytes).
    void CityAssets_LoadCharObjs()
    {
        loadModelList(globals::kPathCharObjA3d, globals::charObjectModels, InstanceModel_ctor);
    }

    PORT_FN(CityAssets_LoadCharObjs);

    // Loads DATA\A3D\OBJECT.A3D into the table at objectModels (base objects of 0x60 bytes).
    void CityAssets_LoadObjects()
    {
        loadModelList(globals::kPathObjectA3d, globals::objectModels, InstanceBase_ctor);
    }

    PORT_FN(CityAssets_LoadObjects);

    // The state machine over the asset loads, one step per call (the count of loads done is in myHomeLoadsDone): 0 makes the shared file
    // object (0x8000) and clears the part table (83 words), 1 characters, 2 objects, 3 character objects, 4 the MYHOME files,
    // 5 deletes the file object. Gives 1 while there is more to do, 0 after the last.
    int CityAssets_LoadStep()
    {
        const uint32_t load = globals::assetLoadsDone;
        if (load >= 6)
            return 0;
        switch (load)
        {
        case 0:
        {
            const GuestPtr<GameFile> file = lifetime::create(File_ctor, 0x8000);
            const int32_t done = globals::assetLoadsDone;
            globals::assetLoadFile = file;
            globals::assetLoadStep = 0;
            globals::assetLoadIndex = 0;
            globals::assetLoadsDone = done + 1;
            globals::assetLoadCount = 0;
            for (uint32_t slot = 0; slot < 83; ++slot)
                globals::charParts[slot] = null;
            break;
        }
        case 1:
            CityAssets_LoadChars();
            break;
        case 2:
            CityAssets_LoadObjects();
            break;
        case 3:
            CityAssets_LoadCharObjs();
            break;
        case 4:
            CityAssets_LoadMyHome();
            break;
        default:
        {
            lifetime::destroy(*globals::assetLoadFile.ptr(), File_dtor);
            ++globals::assetLoadsDone;
            break;
        }
        }
        return 1;
    }

    PORT_FN(CityAssets_LoadStep);
}
