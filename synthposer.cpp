#include "synthposer.h"

const s8* KEY_STRINGS[44] = {
    "LShift", "A", "Z", "X", "D", "C", "F", "V", "B", "H", "N", "J", "M", 
    "K", ",", ".", ";", "/", "'", "RShift", "TAB", "1", "Q", "2", "W", "3", 
    "E", "R", "5", "T", "6", "Y", "U", "8", "I", "9", "O", "0", "P", "[", 
    "=", "]", "Bkspc",  "\\", 
};

static bool keyPressedOnce(u8 key){
    if(os->keys[key] && !os->keyLocks[key]){
        os->keyLocks[key] = true;
        return true;
    }else if(!os->keys[key]){
        os->keyLocks[key] = false;
    }
    return false;
}

static bool mouseButtonPressedOnce(u8 button){
    if(os->mouseButtons[button] && !os->mouseLocks[button]){
        os->mouseLocks[button] = true;
        return true;
    }else if(!os->mouseButtons[button]){
        os->mouseLocks[button] = false;
    }
    return false;
}

static void debugPrint(s8* text, ...){
    s8 buffer[256];
    va_list argptr;
    va_start(argptr, text);
    os->buildVariableStringV(buffer, text, argptr);
    va_end(argptr);

    os->setColor2D(0, 0, 0, 1);
    os->setFontSize(PCT1V(0.01665));
    os->drawText(buffer, sp->debugPrintXPosition, sp->debugPrintYPosition);
    sp->debugPrintYPosition += sp->debugPrintYMoveAmt;
}

static f32 getSynthNoteAmplitude(SynthNote* note, f32 t){
    f32 amp = 0;
    f32 releaseAmp = 0;

    SynthInstrument* inst = note->instrument;
    SynthComposition* comp = &sp->currentComposition;

    if(comp->instrumentSolo && !inst->solo){
        return 0;
    }

    if(inst->muted){
        return 0;
    }
    if(note->offTime == 0 || t < note->offTime){
        f32 lifeTime = t - note->onTime;
        if(lifeTime <= inst->attackTime){
            amp = (lifeTime / inst->attackTime) * inst->startAmplitude;
        }

        if(lifeTime > inst->attackTime && lifeTime <= (inst->attackTime + inst->decayTime)){
            amp = ((lifeTime - inst->attackTime) / inst->decayTime) * (inst->sustainAmplitude - inst->startAmplitude) + inst->startAmplitude;
        }

        if(lifeTime > (inst->attackTime + inst->decayTime)){
            amp = inst->sustainAmplitude;
        }
    }else{
        f32 lifeTime = note->offTime - note->onTime;
        if(lifeTime <= inst->attackTime){
            releaseAmp = (lifeTime / inst->attackTime) * inst->startAmplitude;
        }

        if(lifeTime > inst->attackTime && lifeTime <= (inst->attackTime + inst->decayTime)){
            releaseAmp = ((lifeTime - inst->attackTime) / inst->decayTime) * (inst->sustainAmplitude - inst->startAmplitude) + inst->startAmplitude;
        }

        if(lifeTime > (inst->attackTime + inst->decayTime)){
            releaseAmp = inst->sustainAmplitude;
        }

        amp = ((t - note->offTime) / inst->releaseTime) * (0.0 - inst->sustainAmplitude) + inst->sustainAmplitude;
    }

    if(amp < 0.0001){
        amp = 0;
    }

    return amp;
}

static f32 oscillate(f32 t, f32 freq, u32 type, f32 lfoHz = 0, f32 lfoAmp = 0){
    f32 newFreq = freq * TAU * t + lfoAmp * freq * sin(lfoHz * TAU * t);
    switch(type){
        case SINE_WAVE:{ 
            return sinf(newFreq);
        }
        case SQUARE_WAVE:{ 
            return sinf(newFreq) > 0 ? 1 : -1;
        }
        case TRIANGLE_WAVE:{ 
            return asinf(sinf(newFreq)) * (2.0 / PI);
        }
        case SAWTOOTH_WAVE:{ 
            f32 nf = freq + lfoAmp * sin(lfoHz * t * TAU);
            f32 pd = 1.0 / nf;
            f32 vv = fmodf(t, pd) / pd;
            return vv * 2 - 1;
        }
        case PURE_NOISE_WAVE:{
            return sp->prng.randF32(-1, 1);
        }
        case PITCHED_NOISE_WAVE:{
            static f32 rv;
            static u32 pv;
            u32 nv = newFreq;
            if(nv != pv){
                rv = sp->prng.randF32(-1, 1);
            }
            pv = nv;
            return rv;
        }
        case SPECIAL_NOISE_WAVE:{
            PRNG p((u32)newFreq);
            return p.randF32(-1, 1);
        }
        default:{
            return 0;
        }
    }
}

static f32 getNoiseValue(f32 t){
    f32 totalValue = 0;
    for(u32 i = 0; i < sp->totalNotesActive; i++){
        SynthNote* note = &sp->activeNotes[i];
        if(note->offTime > 0 && os->getAudioStreamTime() > note->offTime + note->instrument->releaseTime){
            sp->activeNotes[i] = sp->activeNotes[sp->totalNotesActive - 1];
            sp->totalNotesActive--;
            i--;
            continue;
        }

        f32 am = getSynthNoteAmplitude(note, t);
        f32 fr = 0;
        for(u32 j = 0; j < note->instrument->totalOscillators; j++){
            if(note->instrument->oscillators[j].muted){
                continue;
            }else if(note->instrument->oscillatorSolo && !note->instrument->oscillators[j].solo){
                continue;
            }

            f32 v = note->instrument->oscillators[j].amplitude * 
                    oscillate(t, 
                             (note->frequency + note->instrument->oscillators[j].frequencyOffset) * note->instrument->oscillators[j].frequencyMultiple, 
                             note->instrument->oscillators[j].waveType,
                             note->instrument->oscillators[j].lfoFrequncy,
                             note->instrument->oscillators[j].lfoAmplitude);

            fr += v * note->instrument->volume;
        }
        totalValue += note->instrument->volume * am * fr;
    }

    return clamp(totalValue, -1, 1) * sp->masterVolume;
}

static void getNoiseValue2(f32 t, f32* l, f32* r){
    f32 totalValueL = 0;
    f32 totalValueR = 0;
    for(u32 i = 0; i < sp->totalNotesActive; i++){
        SynthNote* note = &sp->activeNotes[i];
        if(note->offTime > 0 && t > note->offTime + note->instrument->releaseTime){
            sp->activeNotes[i] = sp->activeNotes[sp->totalNotesActive - 1];
            sp->totalNotesActive--;
            i--;
            continue;
        }
        f32 am = getSynthNoteAmplitude(note, t);
        f32 fr = 0;
        for(u32 j = 0; j < note->instrument->totalOscillators; j++){
            f32 v = 0;
            if(note->instrument->oscillators[j].muted){
                continue;
            }else if(note->instrument->oscillatorSolo && !note->instrument->oscillators[j].solo){
                continue;
            }

            v = note->instrument->oscillators[j].amplitude * 
                    oscillate(t, 
                            (note->frequency + note->instrument->oscillators[j].frequencyOffset) * note->instrument->oscillators[j].frequencyMultiple, 
                            note->instrument->oscillators[j].waveType,
                            note->instrument->oscillators[j].lfoFrequncy,
                            note->instrument->oscillators[j].lfoAmplitude);
            
            fr += v * note->instrument->volume;
        }
        f32 value = note->instrument->volume * am * fr;

        f32 lte = note->instrument->pan <= 0.5;
        f32 gte = note->instrument->pan >= 0.5;
        f32 lt  = note->instrument->pan < 0.5;
        f32 gt  = note->instrument->pan > 0.5;

        totalValueL += (value * lte) + ((value * gt) * ((-2 * note->instrument->pan) + 2));
        totalValueR += (value * gte) + ((value * lt) * (2 * note->instrument->pan));
    }
    *l = clamp(totalValueL, -1, 1) * sp->masterVolume;
    *r = clamp(totalValueR, -1, 1) * sp->masterVolume;
}

static bool saveInstrument(SynthInstrument* inst, bool overwrite){
    os->buildVariableString(sp->newInstrumentFile, "%s%s", os->pathToApplication, "instruments");
    
    if(!os->checkIfDirectoryExists(sp->newInstrumentFile)){
        os->createDirectory(sp->newInstrumentFile);
    }

    appendString(sp->newInstrumentFile, "/*");

    if(!overwrite){
        os->getListOfFilesInDirectory(sp->newInstrumentFile, sp->listBuffer, &sp->listLength);
        s8* c = sp->listBuffer;
        s8* d = sp->newInstrumentName;
        while(*c){
            if(*c == '\n'){
                *d = 0;
                if(compareStrings(sp->newInstrumentName, inst->name)){
                    return false;
                }

                d = sp->newInstrumentName - 1;
            }else{
                *d = *c;
            }
            c++;
            d++;
        }
    }

    u8* fptr = sp->fileUploadBuffer;
    WI_PTR(fptr, inst->attackTime, f32);
    WI_PTR(fptr, inst->decayTime, f32);
    WI_PTR(fptr, inst->releaseTime, f32);
    WI_PTR(fptr, inst->sustainAmplitude, f32);
    WI_PTR(fptr, inst->startAmplitude, f32);
    WI_PTR(fptr, inst->pan, f32);
    WI_PTR(fptr, inst->volume, f32);
    WI_PTR(fptr, inst->minAttack, f32);
    WI_PTR(fptr, inst->maxAttack, f32);
    WI_PTR(fptr, inst->minDecay, f32);
    WI_PTR(fptr, inst->maxDecay, f32);
    WI_PTR(fptr, inst->minRelease, f32);
    WI_PTR(fptr, inst->maxRelease, f32);
    WI_PTR(fptr, inst->totalOscillators, u8);

    for(u32 i = 0; i < inst->totalOscillators; i++){
        SynthOscillator* osc = &inst->oscillators[i];
        WI_PTR(fptr, (u8)osc->waveType, u8);
        WI_PTR(fptr, osc->amplitude, f32);
        WI_PTR(fptr, osc->frequencyMultiple, f32);
        WI_PTR(fptr, osc->frequencyOffset, f32);
        WI_PTR(fptr, osc->lfoFrequncy, f32);
        WI_PTR(fptr, osc->lfoAmplitude, f32);
        WI_PTR(fptr, osc->minFreq, f32);
        WI_PTR(fptr, osc->maxFreq, f32);
        WI_PTR(fptr, osc->minOffset, f32);
        WI_PTR(fptr, osc->maxOffset, f32);
        WI_PTR(fptr, osc->minLFOHz, f32);
        WI_PTR(fptr, osc->maxLFOHz, f32);
        WI_PTR(fptr, osc->minLFOAmps, f32);
        WI_PTR(fptr, osc->maxLFOAmps, f32);
    }

    os->buildVariableString(sp->newInstrumentFile, "%s%s%s", os->pathToApplication, "instruments/", inst->name);
    os->createFile(sp->newInstrumentFile, sp->fileUploadBuffer, fptr - sp->fileUploadBuffer, false);

    return true;
}

static void loadInstrument(s8* fileName, SynthInstrument* inst){
    os->buildVariableString(sp->newInstrumentFile, "%s%s%s", os->pathToApplication, "instruments/", fileName);
    os->readFileIntoBuffer(sp->newInstrumentFile, sp->fileUploadBuffer);
    s8* c = fileName;
    s8* d = inst->name;
    while(*c){
        *d++ = *c++;
    }
    *d = 0;

    u8* fptr = sp->fileUploadBuffer;
    inst->attackTime = RI_PTR(fptr, f32);
    inst->decayTime = RI_PTR(fptr, f32);
    inst->releaseTime = RI_PTR(fptr, f32);
    inst->sustainAmplitude = RI_PTR(fptr, f32);
    inst->startAmplitude = RI_PTR(fptr, f32);
    inst->pan = RI_PTR(fptr, f32);
    inst->volume = RI_PTR(fptr, f32);
    inst->minAttack = RI_PTR(fptr, f32);
    inst->maxAttack = RI_PTR(fptr, f32);
    inst->minDecay = RI_PTR(fptr, f32);
    inst->maxDecay = RI_PTR(fptr, f32);
    inst->minRelease = RI_PTR(fptr, f32);
    inst->maxRelease = RI_PTR(fptr, f32);
    inst->totalOscillators = RI_PTR(fptr, u8);
    for(u32 i = 0; i < inst->totalOscillators; i++){
        SynthOscillator* osc = &inst->oscillators[i];
        osc->waveType = (SynthWaveType)RI_PTR(fptr, u8);
        osc->amplitude = RI_PTR(fptr, f32);
        osc->frequencyMultiple = RI_PTR(fptr, f32);
        osc->frequencyOffset = RI_PTR(fptr, f32);
        osc->lfoFrequncy = RI_PTR(fptr, f32);
        osc->lfoAmplitude = RI_PTR(fptr, f32);
        osc->minFreq = RI_PTR(fptr, f32);
        osc->maxFreq = RI_PTR(fptr, f32);
        osc->minOffset = RI_PTR(fptr, f32);
        osc->maxOffset = RI_PTR(fptr, f32);
        osc->minLFOHz = RI_PTR(fptr, f32);
        osc->maxLFOHz = RI_PTR(fptr, f32);
        osc->minLFOAmps = RI_PTR(fptr, f32);
        osc->maxLFOAmps = RI_PTR(fptr, f32);
    }
}

static void loadComposition(s8* fileName){
    SynthComposition* comp = &sp->currentComposition;

    os->buildVariableString(sp->newCompositionFile, "%s%s%s", os->pathToApplication, "compositions/", fileName);
    os->readFileIntoBuffer(sp->newCompositionFile, sp->fileUploadBuffer);
    u8* fptr = sp->fileUploadBuffer;

    copyString(comp->name, fileName);

    comp->channels = RI_PTR(fptr, u8);
    comp->bytesPerSample = RI_PTR(fptr, u8);
    comp->samplesPerSecond = RI_PTR(fptr, u32);
    comp->tempo = RI_PTR(fptr, f32);
    comp->totalMeasures = RI_PTR(fptr, u32);
    comp->totalInstruments = RI_PTR(fptr, u32);
    comp->totalPercussionSets = RI_PTR(fptr, u32);

    comp->totalBeats = 0;
    for(u32 i = 0; i < comp->totalMeasures; i++){
        comp->measures[i].beats = RI_PTR(fptr, u8);
        comp->measures[i].divisions = RI_PTR(fptr, u8);

        comp->totalBeats += comp->measures[i].beats;
    }

    for(u32 i = 0; i < comp->totalInstruments; i++){
        u32 nameLen = RI_PTR(fptr, u8);
        for(u32 j = 0; j < nameLen; j++){
            comp->instruments[i].name[j] = RI_PTR(fptr, s8);
        }
        comp->instruments[i].name[nameLen] = 0;

        comp->totalNotes[i] = RI_PTR(fptr, u32);
        for(u32 j = 0; j < comp->totalNotes[i]; j++){
            comp->notes[i][j].instrument = &comp->instruments[i];
            comp->notes[i][j].frequency = RI_PTR(fptr, f32);
            comp->notes[i][j].onTime = RI_PTR(fptr, f32);
            comp->notes[i][j].offTime = RI_PTR(fptr, f32);
            comp->notes[i][j].key = RI_PTR(fptr, u8);
        }
    }

    for(u32 i = 0; i < comp->totalPercussionSets; i++){
        SynthPercussionSet* ps = &comp->percussionSets[i];
        ps->totalInstruments = RI_PTR(fptr,u8);
        for(u32 j = 0; j < ps->totalInstruments; j++){
            ps->instrumentIndices[j] = RI_PTR(fptr, u8);
            ps->keys[j] = RI_PTR(fptr, u8);
            ps->frequency[j] = RI_PTR(fptr, f32);
            ps->duration[j] = RI_PTR(fptr, f32);
        }
    }

    for(u32 i = 0; i < comp->totalInstruments; i++){
        loadInstrument(comp->instruments[i].name, &comp->instruments[i]);
    }

    comp->lengthInSeconds = (comp->totalBeats / comp->tempo) * 60.0;

    sp->currentInst = &comp->instruments[0];

    // os->stopAudioStream();
    // os->uninitializeAudioStream();
    os->initializeAudioStream(comp->channels, comp->samplesPerSecond, comp->bytesPerSample, 1);
    os->startAudioStream();
    if(comp->channels == 2){
        os->setAudioStreamUpdateFunction2(&getNoiseValue2);
    }else{
        os->setAudioStreamUpdateFunction1(&getNoiseValue);
    }

    sp->state = CREATE_COMPOSITION_STATE;
  }

static bool saveComposition(SynthComposition* comp, bool overwrite){
    os->buildVariableString(sp->newCompositionFile, "%s%s", os->pathToApplication, "compositions");
    if(!os->checkIfDirectoryExists(sp->newCompositionFile)){
        os->createDirectory(sp->newCompositionFile);
    }

    if(!overwrite){
        os->buildVariableString(sp->newCompositionFile, "%s%s", os->pathToApplication, "compositions/*");
        os->getListOfFilesInDirectory(sp->newCompositionFile, sp->listBuffer, &sp->listLength);
        s8* c = sp->listBuffer;
        s8* d = sp->newCompositionFile;
        while(*c){
            if(*c == '\n'){
                *d = 0;
                if(compareStrings(sp->newCompositionFile, comp->name)){
                    return false;
                }

                d = sp->newCompositionFile - 1;
            }else{
                *d = *c;
            }
            c++;
            d++;
        }
    }

    u8* fptr = sp->fileUploadBuffer;
    WI_PTR(fptr, comp->channels, u8);
    WI_PTR(fptr, comp->bytesPerSample, u8);
    WI_PTR(fptr, comp->samplesPerSecond, u32);
    WI_PTR(fptr, comp->tempo, f32);
    WI_PTR(fptr, comp->totalMeasures, u32);
    WI_PTR(fptr, comp->totalInstruments, u32);
    WI_PTR(fptr, comp->totalPercussionSets, u32);

    for(u32 i = 0; i < comp->totalMeasures; i++){
        WI_PTR(fptr, comp->measures[i].beats, u8);
        WI_PTR(fptr, comp->measures[i].divisions, u8);
    }

    for(u32 i = 0; i < comp->totalInstruments; i++){
        WI_PTR(fptr, getLength(comp->instruments[i].name), u8);
        s8* c = comp->instruments[i].name;
        while(*c){
            WI_PTR(fptr, *c, s8);
            c++;
        }

        WI_PTR(fptr, comp->totalNotes[i], u32);
        for(u32 j = 0; j <  comp->totalNotes[i]; j++){
            WI_PTR(fptr, comp->notes[i][j].frequency, f32);
            WI_PTR(fptr, comp->notes[i][j].onTime, f32);
            WI_PTR(fptr, comp->notes[i][j].offTime, f32);
            WI_PTR(fptr, comp->notes[i][j].key, u8);
        }
    }

    for(u32 i = 0; i < comp->totalPercussionSets; i++){
        SynthPercussionSet* ps = &comp->percussionSets[i];
        WI_PTR(fptr, ps->totalInstruments, u8);
        for(u32 j = 0; j < ps->totalInstruments; j++){
            WI_PTR(fptr, ps->instrumentIndices[j], u8);
            WI_PTR(fptr, ps->keys[j], u8);
            WI_PTR(fptr, ps->frequency[j], f32);
            WI_PTR(fptr, ps->duration[j], f32);
        }
    }

    os->buildVariableString(sp->newCompositionFile, "%s%s%s", os->pathToApplication, "compositions/", comp->name);
    os->createFile(sp->newCompositionFile, sp->fileUploadBuffer, fptr - sp->fileUploadBuffer, false);

    return true;
}

static void loadPercussionSample(s8* fileName){
    SynthComposition* comp = &sp->currentComposition;
    SynthPercussionSet* ps = &comp->percussionSets[sp->currentPercIndex];
    os->buildVariableString(sp->newInstrumentFile, "%s%s%s", os->pathToApplication, "instruments/percussion/", fileName);
    os->readFileIntoBuffer(sp->newInstrumentFile, sp->fileUploadBuffer);

    u8* fptr = sp->fileUploadBuffer;
    u32 ilen = RI_PTR(fptr, u32);
    copyString(sp->newInstrumentName, (s8*)fptr, ilen);
    sp->newInstrumentName[ilen] = 0;
    fptr += ilen;
    ps->frequency[ps->totalInstruments] = RI_PTR(fptr, f32);
    ps->duration[ps->totalInstruments] = RI_PTR(fptr, f32);
    ps->keys[ps->totalInstruments] = RI_PTR(fptr, u32);
    
    bool inComp = false;
    for(u32 i = 0; i < comp->totalInstruments; i++){
        if(compareStrings(sp->newInstrumentName, comp->instruments[i].name)){
            ps->instrumentIndices[ps->totalInstruments++] = i;
            inComp = true;
            break;
        }
    }

    if(!inComp){
        loadInstrument(sp->newInstrumentName, &comp->instruments[comp->totalInstruments]);
        ps->instrumentIndices[ps->totalInstruments++] = comp->totalInstruments++;
    }
}

static void savePercussionSample(SynthInstrument* inst, s8* name, f32 frequency, f32 duration, u32 key){
    os->buildVariableString(sp->newInstrumentFile, "%s%s", os->pathToApplication, "instruments/percussion");
    if(!os->checkIfDirectoryExists(sp->newInstrumentFile)){
        os->createDirectory(sp->newInstrumentFile);
    }
    appendString(sp->newInstrumentFile, "/*");
    os->getListOfFilesInDirectory(sp->newInstrumentFile, sp->listBuffer, &sp->listLength);
    s8* c = sp->listBuffer;
    s8* d = sp->newInstrumentName;
    u32 copyCtr = 1;
    while(*c){
        if(*c == '\n'){
            *d = 0;
            if(compareStrings(sp->newInstrumentName, name)){
                u32 l = getLength(name);
                name[l] = '0' + copyCtr++;
                name[l + 1] = 0;

                c = sp->listBuffer;
                d = sp->newInstrumentName;
                continue;
            }
            d = sp->newInstrumentName - 1;
        }else{
            *d = *c;
        }
        c++;
        d++;
    }

    u32 ilen = getLength(inst->name);
    u8* fptr = sp->fileUploadBuffer;
    WI_PTR(fptr, ilen, u32);
    copyString((s8*)fptr, inst->name);
    fptr += ilen;
    WI_PTR(fptr, frequency, f32);
    WI_PTR(fptr, duration, f32);
    WI_PTR(fptr, key, u32);

    os->buildVariableString(sp->newInstrumentFile, "%s%s%s", os->pathToApplication, "instruments/percussion/", name);
    os->createFile(sp->newInstrumentFile, sp->fileUploadBuffer, fptr - sp->fileUploadBuffer, false);
}



static f32 convertBeatToMusicTime(u32 measure, u32 beat, u32 division){
    SynthComposition* comp = &sp->currentComposition;
    u32 totalBeats = 0;
    for(u32 i = 0; i < measure; i++){
        totalBeats += comp->measures[i].beats;
    }
    totalBeats += beat;
    f32 mbt = ((f32)totalBeats / comp->tempo) * 60.0;
    f32 tmt = (comp->measures[measure].beats / comp->tempo) * 60.0;
    f32 div = comp->measures[measure].beats * comp->measures[measure].divisions;
    f32 dt = 0;
    if(div) {
        dt = tmt / div;
    }

    return mbt + dt * division;
}

static void changeTempo(f32 t){
    SynthComposition* comp = &sp->currentComposition;
    f32 trat = comp->tempo / t;
    for(u32 i = 0; i < comp->totalInstruments; i++){
        for(u32 j = 0; j < comp->totalNotes[i]; j++){
            comp->notes[i][j].onTime *= trat;
            comp->notes[i][j].offTime *= trat;
        }
    }
    comp->tempo = t;
    comp->lengthInSeconds *= trat;
    sp->songInitialLength = comp->lengthInSeconds;
    sp->displayTempo = t;
}

static void syncPlayedNotesToPlayCursor(){
    SynthComposition* comp = &sp->currentComposition;
    for(u32 i = 0; i < comp->totalInstruments; i++){
        comp->notesPlayed[i] = 0;
        for(u32 j = 0; j < comp->totalNotes[i]; j++){
            if(comp->playCursor >= comp->notes[i][j].onTime){
                comp->notesPlayed[i]++;
            }else{
                break;
            }
        }
    }
}

static void handleCompositionPlayback(){
    SynthComposition* comp = &sp->currentComposition;
    f32* playCursor = &comp->playCursor;
    f32 bps = comp->tempo / 60.0;
    if(keyPressedOnce(os->KEY_SPACE)){
        comp->playing = !comp->playing;

        if(comp->playing && comp->looping){
            if(*playCursor > comp->loopEnd){
                *playCursor = comp->loopStart;
                syncPlayedNotesToPlayCursor();
            }
        }
    }
    if(keyPressedOnce(os->KEY_F1)){
        *playCursor = 0;
        for(u32 i = 0; i < comp->totalInstruments; i++){
            comp->notesPlayed[i] = 0;
        }
    }

    if(comp->playing){
        for(u32 i = 0; i < comp->totalInstruments; i++){
            for(u32 j = comp->notesPlayed[i]; j < comp->totalNotes[i]; j++){
                SynthNote* sn = &comp->notes[i][j];
                if(*playCursor >= sn->onTime){
                    SynthNote n = {};
                    n.frequency = sn->frequency;
                    n.instrument = sn->instrument;
                    n.key = sn->key;
                    f32 dur = sn->offTime - sn->onTime;
                    n.onTime = os->getAudioStreamTime();
                    n.offTime = n.onTime + dur;
                    sp->activeNotes[sp->totalNotesActive++] = n;
                    comp->notesPlayed[i]++;
                }
            }
        }

        *playCursor += os->deltaTime;
        if(comp->looping && *playCursor >= comp->loopEnd){
            *playCursor = comp->loopStart;
            
            for(u32 i = 0; i < comp->totalInstruments; i++){
                comp->notesPlayed[i] = 0;
                for(u32 j = comp->notesPlayed[i]; j < comp->totalNotes[i]; j++){
                    if(*playCursor > comp->notes[i][j].onTime){
                        comp->notesPlayed[i]++;
                    }else{
                        break;
                    }
                }
            }
        }
    }
}

static void insertNote(SynthNote* note, u32 instrumentIndex){
    SynthComposition* comp = &sp->currentComposition;
    SynthNote* inotes = comp->notes[instrumentIndex];
    bool found = false; 
    for(u32 i = 0; i < comp->totalNotes[instrumentIndex]; i++){
        if(note->onTime < inotes[i].onTime){
            for(u32 j = comp->totalNotes[instrumentIndex]; j > i; j--){
                comp->notes[instrumentIndex][j] = comp->notes[instrumentIndex][j - 1];
            }
            comp->totalNotes[instrumentIndex]++;
            comp->notes[instrumentIndex][i] = *note;
            found = true;
            break;
        }
    }

    if(!found){
        comp->notes[instrumentIndex][comp->totalNotes[instrumentIndex]] = *note;
        comp->totalNotes[instrumentIndex]++;
    }
    
}

static void recieveNotesFromKeyboard(){
    SynthComposition* comp = &sp->currentComposition;

    for(u32 i = 0; i < 44; i++){
        u32 key = sp->currentKeyboard->keys[i];
        u32 id = i + sp->keyboardOctave * 12;
        if(os->keys[key] && !os->keyLocks[key]){
            os->keyLocks[key] = true;

            bool noteFound = false;
            for(u32 j = 0; j < sp->totalNotesActive; j++){
                if(sp->activeNotes[j].key == id){
                    sp->activeNotes[j].offTime = 0;
                    sp->activeNotes[j].onTime = os->getAudioStreamTime();
                    noteFound = true;
                    break;
                }
            }

            if(!noteFound){
                SynthNote n = {};
                n.instrument = sp->currentInst;
                n.onTime = os->getAudioStreamTime();
                n.offTime = 0;
                n.frequency = sp->currentKeyboard->frequencies[i];
                n.frequency *= 1 << sp->keyboardOctave;
                n.frequency = clamp(n.frequency, sp->currentKeyboard->minFrequency, sp->currentKeyboard->maxFrequency);
                n.key = id;
                sp->activeNotes[sp->totalNotesActive++] = n;
            }

        }else if(!os->keys[key]){
            if(os->keyLocks[key]){
                for(u32 j = 0; j < sp->totalNotesActive; j++){
                    if(sp->activeNotes[j].key == id){
                        sp->activeNotes[j].offTime = os->getAudioStreamTime();
                        if(sp->recordingInstrument && comp->playing){
                            SynthNote nn = sp->activeNotes[j];
                            for(u32 l = 0; l < 88; l++){
                                if(sp->currentKeyboard->keys[l] == sp->activeNotes[j].key){
                                    nn.key = l;
                                    break;
                                }
                            }

                            nn.offTime = comp->playCursor;
                            nn.onTime = nn.offTime - (sp->activeNotes[j].offTime - sp->activeNotes[j].onTime);
                            insertNote(&nn, sp->currentInstIndex);
                            comp->notesPlayed[sp->currentInstIndex]++;
                        }

                        break;
                    }
                }
            }
            os->keyLocks[key] = false;
        }
    }
}

static void initStandardSynthKeyboard(SynthKeyboard* kb){
    kb->baseFrequency = 27.5;
    kb->frequencyMultiple = 1.05946309435;

    const u16 stdKbKeys[44] = {
    os->KEY_LEFT_SHIFT, 
    os->KEY_A, 
    os->KEY_Z, 
    os->KEY_X, 
    os->KEY_D, 
    os->KEY_C, 
    os->KEY_F, 
    os->KEY_V, 
    os->KEY_B, 
    os->KEY_H, 
    os->KEY_N, 
    os->KEY_J, 
    os->KEY_M, 
    os->KEY_K, 
    os->KEY_COMMA, 
    os->KEY_PERIOD, 
    os->KEY_SEMI_COLON, 
    os->KEY_FWD_SLASH,
    os->KEY_APOSTROPHE, 
    os->KEY_RIGHT_SHIFT, 
    os->KEY_TAB, 
    os->KEY_1, 
    os->KEY_Q, 
    os->KEY_2, 
    os->KEY_W, 
    os->KEY_3, 
    os->KEY_E, 
    os->KEY_R, 
    os->KEY_5, 
    os->KEY_T, 
    os->KEY_6, 
    os->KEY_Y, 
    os->KEY_U, 
    os->KEY_8, 
    os->KEY_I, 
    os->KEY_9, 
    os->KEY_O, 
    os->KEY_0, 
    os->KEY_P, 
    os->KEY_LEFT_BRACKET, 
    os->KEY_EQUAL, 
    os->KEY_RIGHT_BRACKET,
    os->KEY_BACKSPACE, 
    os->KEY_BK_SLASH, 
    };


    for(u32 i = 0; i < 88; i++){
        if(i < 44){
            kb->keys[i] = stdKbKeys[i];
        }
        kb->frequencies[i] = kb->baseFrequency * pow(kb->frequencyMultiple, i);
    }

    kb->minFrequency = kb->frequencies[0];
    kb->maxFrequency = kb->frequencies[87];
}

static SynthOscillator defaultOscillator(){
    SynthOscillator o = {};
    o.waveType = SINE_WAVE;
    o.amplitude = 1;
    o.frequencyMultiple = 1;
    o.frequencyOffset = 0;
    o.lfoFrequncy = 0;
    o.lfoAmplitude = 0;
    o.minFreq = 0;
    o.maxFreq = 1;
    o.minOffset = 0;
    o.maxOffset = 1;
    o.minLFOHz = 0;
    o.maxLFOHz = 1;
    o.minLFOAmps = 0;
    o.maxLFOAmps = 1;

    return o;
}

static SynthInstrument defaultInstrument(){
    SynthInstrument s = {};
    s8* c = "Deafult";
    s8* d = s.name;
    while(*c){
        *d++ = *c++;
    }
    *d = 0;
    s.volume = 0.5;
    s.attackTime = 0.1;
    s.decayTime = 0.5;
    s.releaseTime = 0.25;
    s.sustainAmplitude = 0.5;
    s.startAmplitude = 1;
    s.minAttack = 0;
    s.maxAttack = 1;
    s.minDecay = 0;
    s.maxDecay = 1;
    s.minRelease = 0;
    s.maxRelease = 1;
    s.totalOscillators = 1;
    s.pan = 0.5;
    s.oscillators[0] = defaultOscillator();
    return s;
}

static void pasteMeasures(u32 start, u32 end, bool overwrite){
    SynthComposition* comp = &sp->currentComposition;

    if(overwrite){
        u32 ctr = 0;
        for(u32 i = start; i < end; i++){
            comp->measures[i] = sp->copiedMeasureBuffer[ctr];
            ctr++;
            ctr %= sp->measuresCopied;
        }
        if(end > comp->totalMeasures){
            comp->totalMeasures += end - comp->totalMeasures;
        }

        comp->totalBeats = 0;
        for(u32 i = 0; i < comp->totalMeasures; i++){
            comp->totalBeats += comp->measures[i].beats;
        }

        u32 beatsToStart = 0;
        u32 beatsBetween = 0;

        for(u32 i = 0; i < start; i++){
            beatsToStart += comp->measures[i].beats;
        }
        for(u32 i = start; i < end; i++){
            beatsBetween += comp->measures[i].beats;
        }

        f32 startTime = ((f32)beatsToStart / comp->tempo) * 60.0;
        f32 dur = ((f32)beatsBetween / comp->tempo) * 60.0;

        for(u32 i = 0; i < comp->totalInstruments; i++){
            f32 timeFromStart = 0;
            for(u32 j = start; j < end; j++){
                f32 measureTime = ((f32)comp->measures[j].beats / comp->tempo) * 60.0;
                f32 toffset = startTime + timeFromStart;
    
                for(u32 l = 0; l < comp->totalNotes[i]; l++){
                    SynthNote* n = &comp->notes[i][l];
                    if(n->onTime >= toffset && n->onTime <= toffset + measureTime){
                        for(u32 m = l; m < comp->totalNotes[i] - 1; m++){
                            comp->notes[i][m] = comp->notes[i][m + 1];
                        }
                        comp->totalNotes[i]--;
                        l--;
                    }else if(n->onTime > toffset + measureTime){
                        break;
                    }
                }
            }

            f32 tsf = 0;
            while(tsf < dur){
                for(u32 j = 0; j < sp->totalCopiedNotes[i]; j++){
                    SynthNote* n = &sp->copiedNoteBuffer[i][j];
                    if(n->onTime + tsf < dur){
                        SynthNote nn = *n;
                        nn.onTime  += startTime + tsf;
                        nn.offTime += startTime + tsf;
                        insertNote(&nn, i);
                    }else{
                        break;
                    }
                }

                tsf += sp->copiedMeasuresTime;
            }
        }
    }else{
        u32 rng = end - start;
        for(u32 i = 0; i < rng; i++){
            u32 cur = start + i;
            u32 end = comp->totalMeasures + i;
            comp->measures[end] = comp->measures[cur];
            comp->measures[cur] = sp->copiedMeasureBuffer[i % sp->measuresCopied];
            comp->totalBeats += comp->measures[cur].beats;
        }
        comp->totalMeasures += rng;

        u32 beatsToStart = 0;
        u32 beatsBetween = 0;

        for(u32 i = 0; i < start; i++){
            beatsToStart += comp->measures[i].beats;
        }
        for(u32 i = start; i < end; i++){
            beatsBetween += comp->measures[i].beats;
        }

        f32 startTime = ((f32)beatsToStart / comp->tempo) * 60.0;
        f32 dur = ((f32)beatsBetween / comp->tempo) * 60.0;

        for(u32 i = 0; i < comp->totalInstruments; i++){
            f32 tsf = 0;
            while(tsf < dur){
                for(u32 j = 0; j < sp->totalCopiedNotes[i]; j++){
                    SynthNote* n = &sp->copiedNoteBuffer[i][j];
                    if(n->onTime + tsf < dur){
                        SynthNote nn = *n;
                        nn.onTime  += startTime + tsf;
                        nn.offTime += startTime + tsf;
                        insertNote(&nn, i);
                    }else{
                        break;
                    }
                }

                tsf += sp->copiedMeasuresTime;
            }
        }
        
    }
    comp->lengthInSeconds = (comp->totalBeats / comp->tempo) * 60.0;
}

static void copyMeasures(u32 start, u32 end){
    SynthComposition* comp = &sp->currentComposition;

    u32 beatsToStart = 0;
    u32 copiedBeats = 0;

    for(u32 i = 0; i < start; i++){
        beatsToStart += comp->measures[i].beats;
    }

    sp->measuresCopied = 0;
    for(u32 i = start; i < end; i++){
        sp->copiedMeasureBuffer[sp->measuresCopied++] = comp->measures[i];
        copiedBeats += comp->measures[i].beats;
    }

    f32 startTime = (beatsToStart / comp->tempo) * 60.0;
    f32 dur = (copiedBeats / comp->tempo) * 60.0;
    f32 endTime = startTime + dur;
    sp->copiedMeasuresTime = dur;

    for(u32 i = 0; i < comp->totalInstruments; i++){
        sp->totalCopiedNotes[i] = 0;
        for(u32 j = 0; j < comp->totalNotes[i]; j++){
            SynthNote* sn = &comp->notes[i][j];
            if(sn->onTime >= startTime && sn->onTime <= endTime){
                SynthNote* nn = &sp->copiedNoteBuffer[i][sp->totalCopiedNotes[i]];
                *nn = *sn;
                nn->onTime -= startTime;
                nn->offTime -= startTime;
                sp->totalCopiedNotes[i]++;
            }
        }
    }
}

static void insertMeasures(u32 loc, u32 amt, u32 beats, u32 divisions){
    SynthComposition* comp = &sp->currentComposition;

    u32 beatsToStart = 0;
    u32 newBeats = 0;

    for(u32 i = 0; i < loc; i++){
        beatsToStart += comp->measures[i].beats;
    }

    for(u32 i = 0; i < amt; i++){
        u32 cur = loc + i;
        u32 end = comp->totalMeasures + i;

        comp->measures[end] = comp->measures[cur];
        comp->measures[cur].beats = beats;
        comp->measures[cur].divisions = divisions;
        newBeats += beats;
    }

    comp->totalMeasures += amt;
    comp->totalBeats += beats * amt;
    comp->lengthInSeconds = (comp->totalBeats / comp->tempo) * 60.0;

    f32 startTime = (beatsToStart / comp->tempo) * 60.0;
    f32 dur = (newBeats / comp->tempo) * 60.0;

    for(u32 i = 0; i < comp->totalInstruments; i++){
        for(u32 j = 0; j < comp->totalNotes[i]; j++){
            SynthNote* sn = &comp->notes[i][j];
            if(sn->onTime >= startTime){
                sn->onTime  += dur;
                sn->offTime += dur;
            }
        }
    }
}

static void modifyMeasures(u32 start, u32 end, u32 beats, u32 divisions){
    SynthComposition* comp = &sp->currentComposition;

    u32 beatsToStart = 0;
    u32 beatsBetween = 0;
    u32 oldBeats = 0;

    for(u32 i = 0; i < start; i++){
        beatsToStart += comp->measures[i].beats;
    }
    for(u32 i = start; i < end; i++){
        comp->totalBeats += beats - comp->measures[i].beats;
        oldBeats += comp->measures[i].beats;
        comp->measures[i].beats = beats;
        comp->measures[i].divisions = divisions;
        beatsBetween += beats;
    }

    comp->lengthInSeconds = (comp->totalBeats / comp->tempo) * 60.0;

    f32 startTime = (beatsToStart / comp->tempo) * 60.0;
    f32 dur = (beatsBetween / comp->tempo) * 60.0;
    f32 oldDur = (oldBeats / comp->tempo) * 60.0;
    f32 dif = oldDur - dur;

    for(u32 i = 0; i < comp->totalInstruments; i++){
        for(u32 j = 0; j < comp->totalNotes[i]; j++){
            SynthNote* sn = &comp->notes[i][j];
            if(sn->onTime < startTime){
                continue;
            }else{
                sn->onTime -= dif;
                sn->offTime -= dif;
            }
        }
    }
}

static void deleteMeasures(u32 start, u32 end){
    SynthComposition* comp = &sp->currentComposition;
    
    u32 beatsToStart = 0;
    u32 beatsBetween = 0;

    for(u32 i = 0; i < start; i++){
        beatsToStart += comp->measures[i].beats;
    }

    for(u32 i = start; i < end; i++){
        comp->totalBeats -= comp->measures[i].beats;
        beatsBetween += comp->measures[i].beats;
    }

    u32 rng = comp->totalMeasures - end;
    for(u32 i = 0; i < rng; i++){
        comp->measures[start + i] = comp->measures[end + i];
    }

    comp->totalMeasures -= end - start;
    comp->lengthInSeconds = (comp->totalBeats / comp->tempo) * 60.0;

    f32 startTime = (beatsToStart / comp->tempo) * 60.0;
    f32 dur = (beatsBetween / comp->tempo) * 60.0;
    f32 endTime = startTime + dur;

    for(u32 i = 0; i < comp->totalInstruments; i++){
        s32 deleteStart = -1;
        u32 deleteCount = 0;
        for(u32 j = 0; j < comp->totalNotes[i]; j++){
            SynthNote* sn = &comp->notes[i][j];
            if(sn->onTime >= startTime && sn->onTime <= endTime){
                if(deleteStart == -1){
                    deleteStart = j;
                }
                deleteCount++;
            }else if(sn->onTime > endTime){
                sn->onTime -= dur;
                sn->offTime -= dur;
            }
        }

        if(deleteCount){
            for(u32 j = 0; j < comp->totalNotes[i] - (deleteStart + deleteCount); j++){
                comp->notes[i][deleteStart + j] = comp->notes[i][deleteStart + deleteCount + j];
            }
            comp->totalNotes[i] -= deleteCount;
        }
    }
}

static void addMeasures(u32 amt, u32 beats, u32 divisions){
    SynthComposition* comp = &sp->currentComposition;

    for(u32 i = 0; i < amt; i++){
        comp->measures[comp->totalMeasures].beats = beats;
        comp->measures[comp->totalMeasures].divisions = divisions;
        comp->totalMeasures++;
        comp->totalBeats += beats;
    }

    comp->lengthInSeconds = (comp->totalBeats / comp->tempo) * 60.0;
}

static void renderGraphControlPanel(f32 x, f32 y, f32 w, f32 h){
    SynthComposition* comp = &sp->currentComposition;
    
    os->setColor2D(0.5, 0.8, 0.9, 1);
    os->fillRectangle(x, y, w, h);
    os->setStrokeSize(h * 0.09);
    os->setColor2D(0, 0, 0, 1);
    os->drawRectangle(x, y, w, h);

    os->setFontSize(h * 0.25);
    os->drawText("Tempo", x + w * 0.017, y + h * 0.15);
    os->setFontSize(h * 0.2);
    os->drawText("Loop", x + w * 0.185, y + h * 0.25);
    s8 buf[64];
    os->buildVariableString(buf, "Time: %.3f", sp->mgMouseMusicTime);
    os->drawText(buf, x + w * 0.9, y + h * 0.1);
    os->buildVariableString(buf, "Measure: %i", sp->mgMouseMeasure + 1);
    os->drawText(buf, x + w * 0.9, y + h * 0.3);
    os->buildVariableString(buf, "Beat: %i", sp->mgMouseBeat + 1);
    os->drawText(buf, x + w * 0.9, y + h * 0.5);
    os->buildVariableString(buf, "Sub-Beat: %i", sp->mgMouseSubBeat + 1);
    os->drawText(buf, x + w * 0.9, y + h * 0.7);

    os->setFontSize(h * 0.23);
    os->drawText("Play Time", x + w * 0.105 , y + h * 0.18);
    os->drawText("Loop Start", x + w * 0.223 , y + h * 0.18);
    os->drawText("Loop End", x + w * 0.315, y + h * 0.18);
    os->setFontSize(h * 0.3); 
    os->drawText("Master Volume", x + w * 0.455, y + h * 0.1);

    if(f32Input(&sp->displayTempo, x + w * 0.007, y + h * 0.5, w * 0.08, h * 0.4)){
        changeTempo(sp->displayTempo);
    }
    f32Input(&comp->playCursor, x + w * 0.1, y + h * 0.5, w * 0.08, h * 0.4);
    checkBox(&comp->looping, x + w * 0.19, y + h * 0.55, w * 0.02, h * 0.3);
    f32Input(&comp->loopStart, x + w * 0.22, y + h * 0.5, w * 0.08, h * 0.4);
    f32Input(&comp->loopEnd, x + w * 0.31, y + h * 0.5, w * 0.08, h * 0.4);

    if(button("", x + w * 0.4, y + h * 0.15, w * 0.04, h * 0.2)){
        sp->playCursorLock = !sp->playCursorLock;
    }
    if(button("", x + w * 0.4, y + h * 0.4, w * 0.04, h * 0.2)){
        sp->loopStartLock = !sp->loopStartLock;
    }
    if(button("", x + w * 0.4, y + h * 0.65, w * 0.04, h * 0.2)){
        sp->loopEndLock = !sp->loopEndLock;
    }

    os->setColor2D(1, 0, 0, 1);
    os->fillRectangle(x + w * 0.404, y + h * 0.175, w * 0.01, h * 0.15);
    os->setColor2D(0, 0, 1, 1);
    os->fillRectangle(x + w * 0.404, y + h * 0.42, w * 0.01, h * 0.15);
    os->setColor2D(0, 1, 1, 1);
    os->fillRectangle(x + w * 0.404, y + h * 0.67, w * 0.01, h * 0.15);
    os->setColor2D(0, 0, 0, 1);
    if(sp->playCursorLock){
        os->fillRectangle(x + w * 0.4175, y + h * 0.2, w * 0.02, h * 0.1);
    }
    if(sp->loopStartLock){
        os->fillRectangle(x + w * 0.4175, y + h * 0.45, w * 0.02, h * 0.1);
    }
    if(sp->loopEndLock){
        os->fillRectangle(x + w * 0.4175, y + h * 0.7, w * 0.02, h * 0.1);
    }


    f32 mvf = sp->masterVolume * 100;
    u32 mv = mvf;
    if(mvf - mv >= 0.5){
        mv++;
    }
    if(u32Input(&mv, x + w * 0.45, y + h * 0.5, w * 0.05, h * 0.4)){
        mv = clamp(mv, 0, 100);
        sp->masterVolume = (f32)mv / 100.0;
    }

    horizontalSlider(x + w * 0.52, y + h * 0.7, w * 0.02, h * 0.34, w * 0.06, &sp->masterVolume);
}

static void renderMeasureGraph(f32 x, f32 y, f32 w, f32 h){
    SynthComposition* comp = &sp->currentComposition;

    static f32 previouseMouseXPosition = 0;
    static f32 previouseMouseYPosition = 0;
    static bool pcgrabbed = false;
    static bool scgrabbed = false;
    static bool ecgrabbed = false;
    f32 topMargin = h * 0.1;
    f32 ytm = y + topMargin;
    f32 numHeight = ytm;
    f32 numOffset = h * 0.02;
    f32 bottom = y + h;
    f32 songGraphWidth = comp->totalBeats * sp->beatWidth;
    f32 compEndX = x + songGraphWidth;
    f32 pcx = map(comp->playCursor, 0, comp->lengthInSeconds, x, compEndX) + sp->scrollX;
    f32 scx = map(comp->loopStart, 0, comp->lengthInSeconds, x, compEndX) + sp->scrollX;
    f32 ecx = map(comp->loopEnd, 0, comp->lengthInSeconds, x, compEndX) + sp->scrollX;
    pcx = clamp(pcx, x, x + w);
    scx = clamp(scx, x, x + w);
    ecx = clamp(ecx, x, x + w);
    f32 pcxTop = y + h * 0.06;
    f32 playCursorSize = h * 0.003;
    f32 pcgx = pcx - w * 0.01;
    f32 pcgy = y + h * 0.01;
    f32 pcgw = w * 0.02;
    f32 pcgh = h * 0.05;
    f32 scgx = scx - w * 0.01;
    f32 ecgx = ecx - w * 0.01;
    f32 xoff = x + sp->scrollX;

    sp->mgMouseMusicTime = map(os->mousePosition.x, xoff, xoff + songGraphWidth, 0, comp->lengthInSeconds);
    sp->mgMouseMusicTime = sp->mgMouseMusicTime < 0 ? 0 : sp->mgMouseMusicTime;

    u32 mouseBeat = map(sp->mgMouseMusicTime, 0, comp->lengthInSeconds, 0, comp->totalBeats);
    
    u32 beatCt = 0;
    for(u32 i = 0; i < comp->totalMeasures; i++){
        beatCt += comp->measures[i].beats;
        if(beatCt > mouseBeat){
            sp->mgMouseMeasure = i;
            f32 bt = map(mouseBeat, 0, comp->totalBeats, 0, comp->lengthInSeconds);
            f32 lob = comp->lengthInSeconds / (f32)comp->totalBeats;
            sp->mgMouseBeat = comp->measures[i].beats - (beatCt - mouseBeat);
            sp->mgMouseSubBeat = map(sp->mgMouseMusicTime, bt, bt + lob, 0, comp->measures[i].divisions);
            break;
        }
    }

    if(gui->leftMouseClickedOnce){
        if(inBounds(os->mousePosition, ecgx, pcgy, pcgw, pcgh)){
            ecgrabbed = true;
        }else if(inBounds(os->mousePosition, scgx, pcgy, pcgw, pcgh)){
            scgrabbed = true;
        }else if(inBounds(os->mousePosition, x, y, w, topMargin)){
            pcgrabbed = true;
        }

    }else if(gui->leftMouseReleased){
        if(pcgrabbed){
            syncPlayedNotesToPlayCursor();
        }

        pcgrabbed = false;
        scgrabbed = false;
        ecgrabbed = false;
    }

    if(os->mouseButtons[os->MOUSE_BUTTON_LEFT]){
        if(pcgrabbed){
            if(sp->playCursorLock){
                comp->playCursor = convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat, sp->mgMouseSubBeat);
            }else{
                comp->playCursor = sp->mgMouseMusicTime;
            }
        }else if(scgrabbed){
            if(sp->loopStartLock){
                comp->loopStart = convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat, sp->mgMouseSubBeat);
            }else{
                comp->loopStart = sp->mgMouseMusicTime;
            }
        }else if(ecgrabbed){
            if(sp->loopEndLock){
                comp->loopEnd = convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat, sp->mgMouseSubBeat);
            }else{
                comp->loopEnd = sp->mgMouseMusicTime;
            }
        }

        if(comp->loopStart > comp->loopEnd){
            comp->loopEnd = comp->loopStart;
        }
    }

    if(inBounds(os->mousePosition, x, y, w, h)){
        if(os->mouseButtons[os->MOUSE_BUTTON_MIDDLE] || (os->keys[os->KEY_ALT] && os->mouseButtons[os->MOUSE_BUTTON_LEFT])){
            f32 dif = os->mousePosition.x - previouseMouseXPosition;
            sp->scrollX += dif;
        }

        f32 pct = sp->mgMouseMusicTime / comp->lengthInSeconds;
        f32 pmw = sp->beatWidth;
        sp->beatWidth += os->mouseScrollDelta * 8;
        if(os->keys[os->KEY_ALT] && os->mouseButtons[os->MOUSE_BUTTON_LEFT]){
            f32 dif = os->mousePosition.y - previouseMouseYPosition;
            sp->beatWidth += dif * 0.1;
        }

        f32 mdif = sp->beatWidth - pmw;
        sp->scrollX -=  mdif * pct * comp->totalBeats;
        
        sp->beatWidth = clamp(sp->beatWidth, 0.01 * w, w);
    }

    sp->scrollX = clamp(sp->scrollX, -songGraphWidth + sp->beatWidth, 0);
    previouseMouseXPosition = os->mousePosition.x;
    previouseMouseYPosition = os->mousePosition.y;


    os->setColor2D(0.95, 0.95, 0.95, 1);
    os->fillRectangle(x, y, w, h);
    os->setColor2D(0, 0, 0, 1);
    os->setStrokeSize(h * 0.01);
    os->drawRectangle(x, y, w, h);
    os->setStrokeSize(h * 0.007);
    os->drawLine(x, ytm, x + w, ytm);
    f32 fsz = sp->beatWidth * 0.25;
    fsz = clamp(fsz, 1, topMargin * 0.9);
    os->setFontSize(fsz);
    f32 xp = x + sp->scrollX;
    for(u32 i = 0; i < comp->totalMeasures; i++){
        SynthMeasure* m = &comp->measures[i];
        s8 num[8];
        
        os->buildVariableString(num, "%i", i + 1);
        if(xp >= x){
            os->setColor2D(0, 0, 0, 1);
            os->drawText(num, xp + w * 0.003, numHeight - fsz - numOffset);
            os->setStrokeSize(h * 0.005);
            os->drawLine(xp, y + h * 0.05, xp, bottom);
        }
        
        for(u32 j = 0; j < m->beats; j++){
            f32 bxp = xp + j * sp->beatWidth;
            if(bxp >= x){
                os->setColor2D(0.4, 0.4, 0.4, 1);
                os->setStrokeSize(h * 0.003);
                os->drawLine(bxp, y + h * 0.07, bxp, bottom);
            }

            if(sp->beatWidth > w * 0.01){
                f32 dw = sp->beatWidth / (f32)m->divisions;
                for(u32 l = 0; l < m->divisions; l++){
                    f32 dxp = bxp + l * dw;
                    if(dxp >= x){
                        os->setColor2D(0.6, 0.6, 0.6, 1);
                        os->setStrokeSize(h * 0.001);
                        os->drawLine(dxp, y + h * 0.09, dxp, bottom);
                    }
                }
            }
        }

        xp += sp->beatWidth * m->beats;
    }

    os->setStrokeSize(playCursorSize);

    f32 a = 0.25;
    if(comp->looping){
        a = 0.9;
    }

    os->setColor2D(0, 0, 1, a);
    os->drawLine(scx, pcxTop, scx, bottom);
    os->fillRectangle(scgx, pcgy, pcgw, pcgh);
    os->setColor2D(0, 0.8, 0.8, a);
    os->drawLine(ecx, pcxTop, ecx, bottom);
    os->fillRectangle(ecgx, pcgy, pcgw, pcgh);

    os->setColor2D(1, 0, 0, 0.9);
    os->drawLine(pcx, pcxTop, pcx, bottom);
    os->fillRectangle(pcgx, pcgy, pcgw, pcgh);

    os->setColor2D(0.3, 0.3, 0.3, 0.5);
    os->fillRectangle(x, y + h * 0.955, w, h * 0.045);

    os->setColor2D(0.1, 0.1, 0.1, 0.7);
    f32 sldrW = w * 0.05;
    f32 sldrX = map(sp->scrollX, 0, -songGraphWidth, x, x + w - sldrW * 0.5);
    os->fillRectangle(sldrX, y + h * 0.955, sldrW, h * 0.045);

    if(inBounds(os->mousePosition, x, y + h * 0.955, w, h * 0.045) &&
       gui->leftMouseClickedOnce){
        sp->canScrollMeasureGraph = true;
    }else if(gui->leftMouseReleased){
        sp->canScrollMeasureGraph = false;
    }

    if(inBounds(gui->lastLeftClickedPosition, x, y + h * 0.955, w, h * 0.045) &&
       sp->canScrollMeasureGraph && 
       os->mouseButtons[os->MOUSE_BUTTON_LEFT]){
        sp->scrollX = map(os->mousePosition.x, x, x + w - sldrW * 0.5, 0, -songGraphWidth);
        sp->scrollX = sp->scrollX > 0 ? 0 : sp->scrollX;
    }
}

static void runLoadPercussionSampleState(){
    os->setColor2D(0.7, 0.8, 0.9, 1);
    os->fillRectangle(PCT4(0, 0, 1, 1));

    s8* c = sp->listBuffer;
    s8* d = sp->newInstrumentName;
    u32 ctr = 0;
    os->setColor2D(0, 0, 0, 1);
    os->setFontSize(PCT1V(0.05));
    while(*c){
        if(*c == '\n'){
            *d = 0;
            f32 yp = 0.15 + 0.07 * ctr - sp->loadScreenScrollY;
            centeredText(sp->newInstrumentName, PCT1V(yp), PCT1H(0), PCT1H(1));
            
            if(inBounds(os->mousePosition, PCT4(0, yp, 1, 0.07))){
                os->setStrokeSize(PCT1V(0.01));
                os->drawRectangle(PCT4(0.2, yp, 0.6, 0.07));
                if(gui->leftMouseReleased){
                    loadPercussionSample(sp->newInstrumentName);
                    sp->state = EDIT_PERCUSSION_SET_STATE;
                }
            }

            d = sp->newInstrumentName;
            ctr++;
        }else{
            *d++ = *c;
        }

        c++;
    }

    os->setColor2D(0.5, 0.6, 0.7, 1);
    os->fillRectangle(PCT4(0, 0, 0.2, 1));
    os->fillRectangle(PCT4(0.8, 0, 0.2, 1));
    os->fillRectangle(PCT4(0, 0, 1, 0.1));
    os->fillRectangle(PCT4(0, 0.8, 1, 0.2));

    if(button("Cancel", PCT4(0.6, 0.85, 0.2, 0.1))){
        sp->state = EDIT_PERCUSSION_SET_STATE;
    }

    sp->loadScreenScrollY -= os->mouseScrollDelta * 0.1;
    sp->loadScreenScrollY = clamp(sp->loadScreenScrollY, 0, (ctr - 1) * 0.07);
}

static void runLoadInstrumentState(){
    os->setColor2D(0.7, 0.8, 0.9, 1);
    os->fillRectangle(PCT4(0, 0, 1, 1));

    s8* c = sp->listBuffer;
    s8* d = sp->newInstrumentName;
    u32 ctr = 0;
    os->setColor2D(0, 0, 0, 1);
    os->setFontSize(PCT1V(0.05));
    while(*c){
        if(*c == '\n'){
            *d = 0;
            f32 yp = 0.15 + 0.07 * ctr - sp->loadScreenScrollY;
            centeredText(sp->newInstrumentName, PCT1V(yp), PCT1H(0), PCT1H(1));
            
            if(inBounds(os->mousePosition, PCT4(0, yp, 1, 0.07))){
                os->setStrokeSize(PCT1V(0.01));
                os->drawRectangle(PCT4(0.2, yp, 0.6, 0.07));
                if(gui->leftMouseReleased){
                    loadInstrument(sp->newInstrumentName, sp->currentInst);
                    sp->state = CREATE_INSTRUMENT_STATE;
                    sp->oscillatorIndex = 0;
                }
            }

            d = sp->newInstrumentName;
            ctr++;
        }else{
            *d++ = *c;
        }

        c++;
    }

    os->setColor2D(0.5, 0.6, 0.7, 1);
    os->fillRectangle(PCT4(0, 0, 0.2, 1));
    os->fillRectangle(PCT4(0.8, 0, 0.2, 1));
    os->fillRectangle(PCT4(0, 0, 1, 0.1));
    os->fillRectangle(PCT4(0, 0.8, 1, 0.2));

    if(button("Cancel", PCT4(0.6, 0.85, 0.2, 0.1))){
        sp->state = CREATE_INSTRUMENT_STATE;
    }

    sp->loadScreenScrollY -= os->mouseScrollDelta * 0.1;
    sp->loadScreenScrollY = clamp(sp->loadScreenScrollY, 0, (ctr - 1) * 0.07);
}

static void runCreateInstrumentState(){
    SynthComposition* comp = &sp->currentComposition;
    SynthInstrument* inst = sp->currentInst;

    os->setColor2D(0.7, 0.8, 0.9, 1);
    os->fillRectangle(0, 0, os->windowResolution.x, os->windowResolution.y);

    if(sp->instrumentSavedMessage){
        os->setColor2D(0, 0, 0, 1);
        os->setFontSize(PCT1V(0.05));
        centeredText("Instrument Saved", PCT1V(0.3), 0, os->windowResolution.x);
        if(button("OK", PCT4(0.45, 0.45, 0.1, 0.1))){
            sp->instrumentSavedMessage = false;
        }
        return;
    }else if(sp->instrumentNameTakenMessage){
        os->setColor2D(0, 0, 0, 1);
        os->setFontSize(PCT1V(0.05));
        centeredText("An instrument with this name already exists.", PCT1V(0.25), 0, os->windowResolution.x);
        centeredText("Overwrite it?", PCT1V(0.35), 0, os->windowResolution.x);
        if(button("OK", PCT4(0.35, 0.5, 0.1, 0.1))){
            if(saveInstrument(sp->currentInst, true)){
                sp->instrumentSavedMessage = true;
            }
            sp->instrumentNameTakenMessage = false;
        }
        if(button("Cancel", PCT4(0.55, 0.5, 0.1, 0.1))){
            sp->instrumentNameTakenMessage = false;
        }

        return;
    }

    f32 kby = 0.65;
    f32 kbt = kby + 0.07;
    f32 opx = 0.65;
    f32 opy = 0.45;
    f32 ikw = (os->windowResolution.x / 88.0) / os->windowResolution.x;
    f32 kbh = 1 - kbt;

    if(sp->recordingSample){
        if(sp->totalNotesActive > 0){
            if(sp->activeNotes[0].offTime == 0){
                sp->sampleRecFrequency = sp->activeNotes[0].frequency;
                sp->sampleRecInstrument = sp->activeNotes[0].instrument;
                sp->sampleRecKey = sp->activeNotes[0].key;
            }else{
                sp->sampleRecDuration = sp->activeNotes[0].offTime - sp->activeNotes[0].onTime;
                savePercussionSample(sp->sampleRecInstrument, sp->newSampleName, sp->sampleRecFrequency, sp->sampleRecDuration, sp->sampleRecKey);
                sp->recordingSample = false;
            }
        }
    }

    if(sp->gui.activeInput == (u32)-1){
        recieveNotesFromKeyboard();
    }

    os->setColor2D(0.75, 0.8, 0.85, 1);
    os->fillRectangle(0, 0, os->windowResolution.x, os->windowResolution.y);

    textInput(sp->currentInst->name, PCT4(0.10, 0.016, 0.20, 0.035));

    if(button("Save", PCT4(0.31, 0.01, 0.05, 0.045))){
        if(*sp->currentInst->name){
            if(saveInstrument(sp->currentInst, false)){
                sp->instrumentSavedMessage = true;
            }else{
                sp->instrumentNameTakenMessage = true;
            }
        }
    }

    if(button("Load", PCT4(0.37, 0.01, 0.05, 0.045))){
        os->buildVariableString(sp->newInstrumentFile, "%s%s", os->pathToApplication, "instruments");
        if(os->checkIfDirectoryExists(sp->newInstrumentFile)){
            os->buildVariableString(sp->newInstrumentFile, "%s%s", os->pathToApplication, "instruments/*");
            os->getListOfFilesInDirectory(sp->newInstrumentFile, sp->listBuffer, &sp->listLength);
            sp->previousState = sp->state;
            sp->state = LOAD_INSTRUMENT_STATE;
        }
    }

    if(button("Return", PCT4(0.43, 0.01, 0.05, 0.045))){
        sp->state = CREATE_COMPOSITION_STATE;
    }
    
    f32* iptrs[] = {&sp->masterVolume, &inst->volume, &inst->pan, &inst->startAmplitude, &inst->sustainAmplitude};
    s8* istrs[] = {"Master Volume", "Instrument Volume", "Pan", "Start Amplitude", "Sustain Amplitude"};
    for(u32 i = 0; i < 5; i++){
        f32 sy = 0.145 + i * 0.06;

        f32 w, h;
        os->setFontSize(PCT1V(0.02));
        os->getTextDimensions(istrs[i], &w, &h);
        os->setColor2D(0, 0, 0, 1);
        os->drawText(istrs[i], PCT1H(0.105) - w, PCT1V(sy) - h * 0.5);
        
        f32Input(iptrs[i], PCT4(0.2, sy - 0.015, 0.03, 0.03));
        horizontalSlider(PCT4(0.12, sy, 0.02, 0.025), PCT1V(0.11), iptrs[i]);
    }

    f32* jptrs[] = {&inst->attackTime, &inst->decayTime, &inst->releaseTime};
    f32* mmptr[] = {&inst->minAttack, &inst->minDecay, &inst->minRelease, &inst->maxAttack, &inst->maxDecay, &inst->maxRelease};
    s8* jstrs[] = {"Attack", "Decay", "Release"};

    for(u32 i = 0; i < 3; i++){
        f32 sx = 0.25 + i * 0.12;
        f32 sx2 = 0.25 + (i + 1) * 0.12;

        os->setFontSize(PCT1V(0.025));
        os->setStrokeSize(PCT1V(0.005));
        os->setColor2D(0, 0, 0, 1);
        os->drawRectangle(PCT4(sx, 0.1, sx2 - sx, 0.33));
        centeredText(jstrs[i], PCT1V(0.1), PCT1H(sx), PCT1H(sx2));
    

        f32Input(mmptr[i + 3], PCT4(sx + 0.05, 0.145, 0.05, 0.025));
        f32Input(mmptr[i], PCT4(sx + 0.05, 0.38, 0.05, 0.025));
        f32Input(jptrs[i], PCT4(sx + 0.01, 0.265, 0.05, 0.025));
        verticalSlider(PCT4(sx + 0.08, 0.35, 0.02, 0.025), PCT1V(0.15), jptrs[i], *mmptr[i], *mmptr[i + 3]);
    }

    if(button("Add Oscillator", PCT4(0.01, 0.468, 0.055, 0.04))){
        if(sp->currentInst->totalOscillators < sp->currentInst->MAX_OCILLATORS){
            sp->oscillatorIndex = sp->currentInst->totalOscillators;
            sp->currentInst->oscillators[sp->oscillatorIndex] = defaultOscillator();
            sp->currentInst->totalOscillators++;
        }
    }

    if(inst->totalOscillators > 0){

        f32* lptrs[] = {&inst->oscillators[sp->oscillatorIndex].frequencyMultiple, 
                        &inst->oscillators[sp->oscillatorIndex].minFreq,
                        &inst->oscillators[sp->oscillatorIndex].maxFreq,
                        &inst->oscillators[sp->oscillatorIndex].frequencyOffset,
                        &inst->oscillators[sp->oscillatorIndex].minOffset,
                        &inst->oscillators[sp->oscillatorIndex].maxOffset, 
                        &inst->oscillators[sp->oscillatorIndex].lfoFrequncy, 
                        &inst->oscillators[sp->oscillatorIndex].minLFOHz,
                        &inst->oscillators[sp->oscillatorIndex].maxLFOHz,
                        &inst->oscillators[sp->oscillatorIndex].lfoAmplitude,
                        &inst->oscillators[sp->oscillatorIndex].minLFOAmps,
                        &inst->oscillators[sp->oscillatorIndex].maxLFOAmps};
        s8* lstrs[] = {"Frequency", "Offset", "LFO Hz", "LFO Amps"};

        for(u32 i = 0; i < 4; i++){
            f32 ox = PCT1H(0.14 + i * 0.13);
            f32 oy = PCT1V(0.62);

            os->setColor2D(0, 0, 0, 1);
            os->setFontSize(PCT1V(0.015));
            os->drawText(lstrs[i], ox + PCT1H(0.011), oy - PCT1V(0.08));
            os->setFontSize(PCT1V(0.014));
            os->drawText("min", ox - PCT1H(0.067), oy);
            os->drawText("max", ox - PCT1H(0.067), oy - PCT1V(0.1));

            u32 idx = i * 3;
            verticalSlider(ox + PCT1H(0.0), oy + PCT1V(0.01), PCT2(0.015, 0.02), PCT1V(0.1), lptrs[idx], *lptrs[idx + 1], *lptrs[idx + 2]);
            f32Input(lptrs[idx], ox - PCT1H(0.05), oy - PCT1V(0.052), PCT2(0.03, 0.025));
            f32Input(lptrs[idx + 2], ox - PCT1H(0.05), oy - PCT1V(0.1), PCT2(0.03, 0.025));
            f32Input(lptrs[idx + 1], ox - PCT1H(0.05), oy - PCT1V(0.005), PCT2(0.03, 0.025));
        }

        
        os->setColor2D(0, 0, 0, 1);
        os->setFontSize(PCT1V(0.03));
        s8 tbuf[32];
        os->buildVariableString(tbuf, "Oscillator %i of %i", sp->oscillatorIndex + 1, inst->totalOscillators);
        os->drawText(tbuf, PCT2(0.08, opy + 0.02));    

        if(button("Next", PCT4(opx - 0.065, 0.6, 0.05, 0.04))){
            if(sp->oscillatorIndex == sp->currentInst->totalOscillators - 1){
                sp->oscillatorIndex = 0;
            }else{
                sp->oscillatorIndex++;
            }
        }
        if(button("Prev", PCT4(0.01, 0.6, 0.05, 0.04))){
            if(sp->oscillatorIndex == 0){
                sp->oscillatorIndex = sp->currentInst->totalOscillators - 1;
            }else{
                sp->oscillatorIndex--;
            }
        }

        if(button("X", PCT4(opx - 0.027, 0.46, 0.020, 0.035))){
            if(sp->currentInst->totalOscillators > 0){
                for(u32 i = sp->oscillatorIndex; i < sp->currentInst->totalOscillators - 1; i++){
                    sp->currentInst->oscillators[i] = sp->currentInst->oscillators[i + 1];
                }
                if(sp->oscillatorIndex > 0){
                    sp->oscillatorIndex--;
                }

                sp->currentInst->totalOscillators--;
            }
        }

        if(button("", PCT4(opx - 0.05, 0.51, 0.020, 0.035))){
            sp->currentInst->oscillators[sp->oscillatorIndex].muted = !sp->currentInst->oscillators[sp->oscillatorIndex].muted;
        }
        if(button("", PCT4(opx - 0.05, 0.55, 0.020, 0.035))){
            sp->currentInst->oscillators[sp->oscillatorIndex].solo = !sp->currentInst->oscillators[sp->oscillatorIndex].solo;

            if(!sp->currentInst->oscillators[sp->oscillatorIndex].solo){
                bool nbv = false;
                for(u32 i = 0; i < sp->currentInst->totalOscillators; i++){
                    if(sp->currentInst->oscillators[i].solo){
                        nbv = true;
                        break;
                    }
                }

                sp->currentInst->oscillatorSolo = nbv;
            }else{
                sp->currentInst->oscillatorSolo = true;
            }
        }

        if(sp->currentInst->oscillators[sp->oscillatorIndex].muted){
            os->setColor2D(1, 0, 0, 1);
        }else{
            os->setColor2D(0, 0, 0, 1);
        }
        os->setFontSize(PCT1V(0.025));
        os->drawText("M", PCT2(opx - 0.0465, 0.513));
        
        if(sp->currentInst->oscillators[sp->oscillatorIndex].solo){
            os->setColor2D(1, 0, 0, 1);
        }else{
            os->setColor2D(0, 0, 0, 1);
        }
        os->setFontSize(PCT1V(0.025));
        os->drawText("S", PCT2(opx - 0.0445, 0.555));

        s8* wtStr[] = {"Wave Type: Sine", "Wave Type: Square", "Wave Type: Triangle", 
                    "Wave Type: Sawtooth", "Wave Type: Pure Noise", "Wave Type: Pitched Noise", 
                    "Wave Type: Speacial Noise" };
        toggleSwitch(wtStr, (u32*)&inst->oscillators[sp->oscillatorIndex].waveType, 7, PCT4(0.225, 0.46, 0.12, 0.045));

        f32 sy = 0.48;
        f32 sx = 0.38;
        os->setFontSize(PCT1V(0.025));
        os->setColor2D(0, 0, 0, 1);
        os->drawText("Amplitude", PCT1H(sx), PCT1V(sy - 0.015));
        
        f32Input(&inst->oscillators[sp->oscillatorIndex].amplitude, PCT4(sx + 0.16, sy - 0.015, 0.03, 0.03));
        horizontalSlider(PCT4(sx + 0.08, sy, 0.02, 0.025), PCT1V(0.11), &inst->oscillators[sp->oscillatorIndex].amplitude);
    }


    os->setColor2D(0, 0, 0, 1);
    os->setStrokeSize(PCT1V(0.01));
    os->drawLine(PCT4(0, kby, 1, kby));
    os->drawLine(PCT4(opx, 0, opx, kby));
    os->setStrokeSize(PCT1V(0.005));
    os->drawLine(PCT4(0, 0.07, opx, 0.07));
    os->drawLine(PCT4(0, opy, opx, opy));

    os->setFontSize(PCT1V(0.03));
    os->drawText("Name", PCT2(0.05, 0.014));
    os->buildVariableString((s8*)sp->fileUploadBuffer, "Octave %i", sp->keyboardOctave);
    centeredText((s8*)sp->fileUploadBuffer, PCT1V(0.67), 0, os->windowResolution.x);
    os->setFontSize(PCT1V(0.02));
    os->drawText("Record Percussion Sample", PCT2(0.67, 0.675));

    if(button(">", PCT4(0.55, 0.67, 0.05, 0.04)) || keyPressedOnce(os->KEY_RIGHT)){
        sp->keyboardOctave++;
        if(sp->keyboardOctave > 4){
            sp->keyboardOctave = 4;
        } 
    }
    if(button("<", PCT4(0.4, 0.67, 0.05, 0.04)) || keyPressedOnce(os->KEY_LEFT)){
        sp->keyboardOctave--;
        if(sp->keyboardOctave < 0){
            sp->keyboardOctave = 0;
        }
    }

    if(button("", PCT4(0.97, 0.665, 0.025, 0.045))){
        if(sp->newSampleName){
            sp->recordingSample = !sp->recordingSample;
        }
    } 
    if(textInput(sp->newSampleName, PCT4(0.81, 0.668, 0.15, 0.04)));

    os->setColor2D(0.2 + 0.7 * sp->recordingSample, 0, 0, 1);
    os->fillEllipse(PCT4(0.97 + 0.0125, 0.665 + 0.0225, 0.01, 0.0175));
    
    sp->keyboardSprite.rotation = 0;
    os->renderSprite2D(&sp->keyboardSprite, PCT4(0, kbt, 1, 1 - kbt));
    os->setColor2D(0, 0, 0, 0.25);
    f32 od = ikw * 12;
    f32 ow = ikw * 44;
    f32 ospc = sp->keyboardOctave * od;
    os->fillRectangle(PCT4(0, kbt, ospc, 1 - kbt));
    os->fillRectangle(PCT4(ospc + ow, kbt, 1 - ospc + ow, 1 - kbt));

    for(u32 j = 0; j < sp->totalNotesActive; j++){
        SynthNote* n = &sp->activeNotes[j];
        f32 alph = 0.3;

        if(n->offTime == 0 || os->getAudioStreamTime() < n->offTime){
            alph = 0.9;
        }
        if(n->key & 1){
            os->setColor2D(1, 0, 0, alph);
        }else{
            os->setColor2D(0, 0, 1, alph);
        }
        os->fillRectangle(PCT4(n->key * ikw, kbt, ikw, kbh));
    }   

    for(u32 i = 0; i < 88; i++){
        f32 kbx = i * ikw;
        f32 alph = 0.3;

        if(inBounds(os->mousePosition, PCT4(kbx, kbt, ikw, kbh))){
            if(gui->leftMouseClickedOnce || 
              (os->mouseButtons[os->MOUSE_BUTTON_LEFT] && !inBounds(gui->previousMousePosition, PCT4(kbx, kbt, ikw, kbh)))){    
                SynthNote n = {};
                n.key = i;
                n.instrument = sp->currentInst;
                n.frequency = sp->currentKeyboard->frequencies[i];
                n.offTime = 0;
                n.onTime = os->getAudioStreamTime();
                sp->activeNotes[sp->totalNotesActive++] = n;
            }else if(gui->leftMouseReleased){
                for(u32 j = 0; j < sp->totalNotesActive; j++){
                    if(sp->activeNotes[j].offTime == 0 && sp->activeNotes[j].key == i){
                        sp->activeNotes[j].offTime = os->getAudioStreamTime();
                        break;
                    }
                }
            }

            
            f32 iby = PCT1V(0.9);
            f32 ibw = PCT1H(0.05); 
            f32 ibx = i * PCT1H(ikw) - ibw * 0.5 + PCT1H(ikw * 0.5);
            f32 ibh = PCT1H(0.053);

            if(ibx < 0){
                ibx = 0;
            }else if(ibx + ibw > os->windowResolution.x){
                ibx = os->windowResolution.x - ibw;
            }

            s8* notes[] = {"A", "A#", "B", "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#"};

            os->setColor2D(0, 1, 1, 0.4);
            os->fillRectangle(PCT4(i * ikw, kbt, ikw, kbh));
            os->setColor2D(0, 0, 0, 0.7);
            os->fillRectangle(ibx, iby, ibw, ibh);

            os->setColor2D(1, 1, 1, 0.8);
            os->setFontSize(ibh * 0.2);
            s8 tbuf[32];
            u32 octave = i / 12;
            os->buildVariableString(tbuf, "%.2fhz", sp->currentKeyboard->frequencies[i]);
            centeredText(tbuf, iby + PCT1V(0.01), ibx, ibx + ibw);
            os->buildVariableString(tbuf, "%s %i", notes[i % 12], octave);
            centeredText(tbuf, iby + PCT1V(0.035), ibx, ibx + ibw);

            u32 krng = sp->keyboardOctave * 12;
            if(i >= krng && i < krng + 44){
                centeredText((s8*)KEY_STRINGS[(i - krng) % 44], iby + PCT1V(0.06), ibx, ibx + ibw);
            }
        }else if(inBounds(gui->previousMousePosition, PCT4(kbx, kbt, ikw, kbh))){
            for(u32 j = 0; j < sp->totalNotesActive; j++){
                if(sp->activeNotes[j].offTime == 0 && sp->activeNotes[j].key == i){
                    sp->activeNotes[j].offTime = os->getAudioStreamTime();
                    break;
                }
            }
        }
    }
}

static void handleMeasureEditor(f32 x, f32 y, f32 w, f32 h){
    SynthComposition* comp = &sp->currentComposition;
    f32 mew = w * 0.25;
    f32 meh = h * 0.4;
    f32 mex = gui->lastRightClickedPosition.x - mew * 0.5;
    f32 mey = gui->lastRightClickedPosition.y - meh * 0.5;
    if(mex < x){
        mex = x;
    }else if(mex + mew > x + w){
        mex = x + w - mew;
    }
    if(mey < y){
        mey = y;
    }else if(mey + meh > y + h){
        mey = y + h - meh;
    }

    if(gui->rightMouseClickedOnce){
        if(inBounds(os->mousePosition, x, y, w, h)){
            sp->measureEdit = true;
            sp->measureEditStart = sp->mgMouseMeasure + 1;
            sp->measureEditMode = MEASURE_EDIT_MODE_SELECT;
        }else{
            sp->measureEdit = false;
            sp->measureEditMode = MEASURE_EDIT_MODE_SELECT;
        }
    }else if(gui->leftMouseClickedOnce){
        if(!inBounds(os->mousePosition, mex, mey, mew, meh)){
            sp->measureEdit = false;
            sp->measureEditMode = MEASURE_EDIT_MODE_SELECT;
        }
    }else if(os->mouseButtons[os->MOUSE_BUTTON_MIDDLE]){
        sp->measureEdit = false;
        sp->measureEditMode = MEASURE_EDIT_MODE_SELECT;
    }

    if(sp->measureEdit){
        os->setColor2D(0, 0, 0, 0.9);
        os->fillRectangle(mex, mey, mew, meh);

        switch(sp->measureEditMode){
            case MEASURE_EDIT_MODE_SELECT:{
                os->setColor2D(1, 1, 1, 1);
                os->setFontSize(meh * 0.1);
                mey += meh * 0.06;
                centeredText("Add Measure(s)", mey + 0.0, mex, mex + mew);

                bool hasMeasures = comp->totalMeasures > 0;
                if(!hasMeasures){
                    os->setColor2D(0.5, 0.5, 0.5, 1);
                }
                centeredText("Delete Measure(s)", mey + meh * 0.15, mex, mex + mew);
                centeredText("Modify Measure(s)", mey + meh * 0.3, mex, mex + mew);
                centeredText("Insert Measure(s)", mey + meh * 0.45, mex, mex + mew);
                centeredText("Copy Measure(s)", mey + meh * 0.6, mex, mex + mew);
                if(sp->measuresCopied){
                    os->setColor2D(1, 1, 1, 1);
                }else{
                    os->setColor2D(0.5, 0.5, 0.5, 1);
                }
                centeredText("Paste Measure(s)", mey + meh * 0.75, mex, mex + mew);
                os->setColor2D(1, 1, 1, 1);

                mey -= meh * 0.01;
                if(inBounds(os->mousePosition, mex, mey, mew, meh * 0.15)){
                    os->setStrokeSize(meh * 0.02);
                    os->drawRectangle(mex, mey, mew, meh * 0.15);
                    if(gui->leftMouseClickedOnce){
                        sp->measureEditMode = MEASURE_EDIT_MODE_ADD;
                    }
                }else if(hasMeasures && inBounds(os->mousePosition, mex, mey + meh * 0.15, mew, meh * 0.15)){
                    os->setStrokeSize(meh * 0.02);
                    os->drawRectangle(mex, mey + meh * 0.15, mew, meh * 0.15);
                    if(gui->leftMouseClickedOnce){
                        sp->measureEditMode = MEASURE_EDIT_MODE_DELETE;
                        sp->measureEditEnd = sp->measureEditStart + 1;
                    }
                }else if(hasMeasures && inBounds(os->mousePosition, mex, mey + meh * 0.3, mew, meh * 0.15)){
                    os->setStrokeSize(meh * 0.02);
                    os->drawRectangle(mex, mey + meh * 0.3, mew, meh * 0.15);
                    if(gui->leftMouseClickedOnce){
                        sp->measureEditMode = MEASURE_EDIT_MODE_MODIFY;
                        sp->measureEditEnd = sp->measureEditStart + 1;
                    }
                }else if(hasMeasures && inBounds(os->mousePosition, mex, mey + meh * 0.45, mew, meh * 0.15)){
                    os->setStrokeSize(meh * 0.02);
                    os->drawRectangle(mex, mey + meh * 0.45, mew, meh * 0.15);
                    if(gui->leftMouseClickedOnce){
                        sp->measureEditMode = MEASURE_EDIT_MODE_INSERT;
                    }
                }else if(hasMeasures && inBounds(os->mousePosition, mex, mey + meh * 0.6, mew, meh * 0.15)){
                    os->setStrokeSize(meh * 0.02);
                    os->drawRectangle(mex, mey + meh * 0.6, mew, meh * 0.15);
                    if(gui->leftMouseClickedOnce){
                        sp->measureEditMode = MEASURE_EDIT_MODE_COPY;
                        sp->measureEditEnd = sp->measureEditStart + 1;
                    }
                }else if(inBounds(os->mousePosition, mex, mey + meh * 0.75, mew, meh * 0.15)){
                    os->setStrokeSize(meh * 0.02);
                    os->drawRectangle(mex, mey + meh * 0.75, mew, meh * 0.15);
                    if(gui->leftMouseClickedOnce && sp->measuresCopied){
                        sp->measureEditMode = MEASURE_EDIT_MODE_PASTE;
                        sp->measureEditEnd = sp->measureEditStart + 1;
                    }
                }
                mey -= meh * 0.05;
                break;
            }
            case MEASURE_EDIT_MODE_ADD:{
                os->setColor2D(1, 1, 1, 0.9);
                os->setFontSize(meh * 0.1);
                centeredText("ADD", mey + meh * 0.05, mex, mex + mew);
                centeredText("OK", mey + meh * 0.8, mex, mex + mew);
                os->setFontSize(meh * 0.04);
                os->drawText("How Many", mex + mew * 0.2, mey + meh * 0.25);
                os->drawText("Beats Per Measure", mex + mew * 0.1, mey + meh * 0.45);
                os->drawText("Divisions Per Beat", mex + mew * 0.1, mey + meh * 0.65);

                u32Input(&sp->measuresToAdd, mex + mew * 0.55, mey + meh * 0.2, mew * 0.4, meh * 0.15);
                u32Input(&comp->beatsPerMeasure, mex + mew * 0.55, mey + meh * 0.4, mew * 0.4, meh * 0.15);
                u32Input(&comp->divisionsPerBeat, mex + mew * 0.55, mey + meh * 0.6, mew * 0.4, meh * 0.15);

                bool activate = false;

                if(inBounds(os->mousePosition, mex, mey + meh * 0.8, mew, meh * 0.12)){
                    os->setColor2D(1, 1, 1, 0.9);
                    os->setStrokeSize(meh * 0.02);
                    os->drawRectangle(mex, mey + meh * 0.8, mew, meh * 0.12);
                    if(gui->leftMouseClickedOnce){
                        activate = true;
                    }
                }

                if(keyPressedOnce(os->KEY_ENTER) && gui->activeInput == (u32)-1){
                    activate = true;
                }

                if(activate){
                    addMeasures(sp->measuresToAdd, comp->beatsPerMeasure, comp->divisionsPerBeat);
                    sp->measureEdit = false;
                    sp->measureEditMode = MEASURE_EDIT_MODE_SELECT;
                }

                break;
            }
            case MEASURE_EDIT_MODE_DELETE:{
                os->setColor2D(1, 1, 1, 0.9);
                os->setFontSize(meh * 0.1);
                centeredText("Delete", mey + meh * 0.05, mex, mex + mew);
                centeredText("OK", mey + meh * 0.8, mex, mex + mew);
                os->drawText("From", mex + mew * 0.1, mey + meh * 0.25);
                os->drawText("To", mex + mew * 0.17, mey + meh * 0.57);

                u32Input(&sp->measureEditStart, mex + mew * 0.5, mey + meh * 0.25, mew * 0.4, meh * 0.15);
                u32Input(&sp->measureEditEnd, mex + mew * 0.5, mey + meh * 0.55, mew * 0.4, meh * 0.15);

                bool activate = false;

                if(keyPressedOnce(os->KEY_ENTER)){
                    activate = true;
                }

                if(inBounds(os->mousePosition, mex, mey + meh * 0.8, mew, meh * 0.12)){
                    os->setColor2D(1, 1, 1, 0.9);
                    os->setStrokeSize(meh * 0.02);
                    os->drawRectangle(mex, mey + meh * 0.8, mew, meh * 0.12);
                    if(gui->leftMouseClickedOnce){
                        activate = true;
                    }
                }

                if(activate){
                    if(sp->measureEditEnd > sp->measureEditStart){
                        if(sp->measureEditStart > 0){
                            sp->measureEditStart--;
                        }
                        if(sp->measureEditEnd > 0){
                            sp->measureEditEnd--;
                        }
                        
                        if(sp->measureEditEnd > comp->totalMeasures){
                            sp->measureEditEnd = comp->totalMeasures;
                        }
                        

                        deleteMeasures(sp->measureEditStart, sp->measureEditEnd);
                    }

                    sp->measureEdit = false;
                    sp->measureEditMode = MEASURE_EDIT_MODE_SELECT;
                }
                break;
            }
            case MEASURE_EDIT_MODE_MODIFY:{
                os->setColor2D(1, 1, 1, 0.9);
                os->setFontSize(meh * 0.1);
                centeredText("Modify", mey + meh * 0.05, mex, mex + mew);
                centeredText("OK", mey + meh * 0.8, mex, mex + mew);
                os->setFontSize(meh * 0.07);
                os->drawText("From", mex + meh * 0.3, mey + meh * 0.25);
                os->drawText("To", mex + meh * 0.39, mey + meh * 0.39);
                os->drawText("Beats", mex + meh * 0.29, mey + meh * 0.51);
                os->drawText("Sub-Beats", mex + meh * 0.14, mey + meh * 0.65);

                u32Input(&sp->measureEditStart, mex + mew * 0.6, mey + meh * 0.25, mew * 0.3, meh * 0.1);
                u32Input(&sp->measureEditEnd, mex + mew * 0.6, mey + meh * 0.38, mew * 0.3, meh * 0.1);
                u32Input(&comp->beatsPerMeasure, mex + mew * 0.6, mey + meh * 0.51, mew * 0.3, meh * 0.1);
                u32Input(&comp->divisionsPerBeat, mex + mew * 0.6, mey + meh * 0.64, mew * 0.3, meh * 0.1);

                bool activate = false;

                if(keyPressedOnce(os->KEY_ENTER)){
                    activate = true;
                }

                if(inBounds(os->mousePosition, mex, mey + meh * 0.8, mew, meh * 0.12)){
                    os->setColor2D(1, 1, 1, 0.9);
                    os->setStrokeSize(meh * 0.02);
                    os->drawRectangle(mex, mey + meh * 0.8, mew, meh * 0.12);
                    
                    if(gui->leftMouseClickedOnce){
                        activate = true;
                    }
                }

                if(activate){
                    if(sp->measureEditEnd > sp->measureEditStart){
                        if(sp->measureEditStart > 0){
                            sp->measureEditStart--;
                        }
                        if(sp->measureEditEnd > 0){
                            sp->measureEditEnd--;
                        }
                        
                        if(sp->measureEditEnd > comp->totalMeasures){
                            sp->measureEditEnd = comp->totalMeasures;
                        }

                        modifyMeasures(sp->measureEditStart, sp->measureEditEnd, comp->beatsPerMeasure, comp->divisionsPerBeat);
                    }

                    sp->measureEdit = false;
                    sp->measureEditMode = MEASURE_EDIT_MODE_SELECT;
                }

                break;
            }
            case MEASURE_EDIT_MODE_INSERT:{
                os->setColor2D(1, 1, 1, 0.9);
                os->setFontSize(meh * 0.1);
                centeredText("Insert", mey + meh * 0.05, mex, mex + mew);
                centeredText("OK", mey + meh * 0.8, mex, mex + mew);
                os->setFontSize(meh * 0.07);
                os->drawText("How Many", mex + meh * 0.13, mey + meh * 0.25);
                os->drawText("At", mex + meh * 0.39, mey + meh * 0.39);
                os->drawText("Beats", mex + meh * 0.29, mey + meh * 0.51);
                os->drawText("Sub-Beats", mex + meh * 0.14, mey + meh * 0.65);

                u32Input(&sp->measuresToAdd, mex + mew * 0.6, mey + meh * 0.25, mew * 0.3, meh * 0.1);
                u32Input(&sp->measureEditStart, mex + mew * 0.6, mey + meh * 0.38, mew * 0.3, meh * 0.1);
                u32Input(&comp->beatsPerMeasure, mex + mew * 0.6, mey + meh * 0.51, mew * 0.3, meh * 0.1);
                u32Input(&comp->divisionsPerBeat, mex + mew * 0.6, mey + meh * 0.64, mew * 0.3, meh * 0.1);

                bool activate = false;

                if(keyPressedOnce(os->KEY_ENTER)){
                    activate = true;
                }

                if(inBounds(os->mousePosition, mex, mey + meh * 0.8, mew, meh * 0.12)){
                    os->setColor2D(1, 1, 1, 0.9);
                    os->setStrokeSize(meh * 0.02);
                    os->drawRectangle(mex, mey + meh * 0.8, mew, meh * 0.12);
                    if(gui->leftMouseClickedOnce){
                        activate = true;
                    }
                }

                if(activate){
                    if(sp->measureEditStart > 0){
                        sp->measureEditStart--;
                    }

                    insertMeasures(sp->measureEditStart, sp->measuresToAdd, comp->beatsPerMeasure, comp->divisionsPerBeat);
                    sp->measureEdit = false;
                    sp->measureEditMode = MEASURE_EDIT_MODE_SELECT;
                }

                break;
            }  
            case MEASURE_EDIT_MODE_COPY:{
                os->setColor2D(1, 1, 1, 0.9);
                os->setFontSize(meh * 0.1);
                centeredText("Copy", mey + meh * 0.05, mex, mex + mew);
                centeredText("OK", mey + meh * 0.8, mex, mex + mew);
                os->drawText("From", mex + mew * 0.1, mey + meh * 0.25);
                os->drawText("To", mex + mew * 0.17, mey + meh * 0.57);

                u32Input(&sp->measureEditStart, mex + mew * 0.5, mey + meh * 0.25, mew * 0.4, meh * 0.15);
                u32Input(&sp->measureEditEnd, mex + mew * 0.5, mey + meh * 0.55, mew * 0.4, meh * 0.15);

                bool activate = false;

                if(keyPressedOnce(os->KEY_ENTER)){
                    activate = true;
                }

                if(inBounds(os->mousePosition, mex, mey + meh * 0.8, mew, meh * 0.12)){
                    os->setColor2D(1, 1, 1, 0.9);
                    os->setStrokeSize(meh * 0.02);
                    os->drawRectangle(mex, mey + meh * 0.8, mew, meh * 0.12);
                    if(gui->leftMouseClickedOnce){
                        activate = true;
                    }
                }

                if(activate){
                    if(sp->measureEditEnd > sp->measureEditStart){
                        if(sp->measureEditStart > 0){
                            sp->measureEditStart--;
                        }
                        if(sp->measureEditEnd > 0){
                            sp->measureEditEnd--;
                        }
                        
                        if(sp->measureEditEnd > comp->totalMeasures){
                            sp->measureEditEnd = comp->totalMeasures;
                        }
                        

                        copyMeasures(sp->measureEditStart, sp->measureEditEnd);
                    }

                    sp->measureEdit = false;
                    sp->measureEditMode = MEASURE_EDIT_MODE_SELECT;
                }

                break;
            }
            case MEASURE_EDIT_MODE_PASTE:{
                os->setColor2D(1, 1, 1, 0.9);
                os->setFontSize(meh * 0.1);
                centeredText("Paste", mey + meh * 0.05, mex, mex + mew);
                centeredText("OK", mey + meh * 0.8, mex, mex + mew);
                os->setFontSize(meh * 0.07);
                os->drawText("From", mex + meh * 0.3, mey + meh * 0.25);
                os->drawText("To", mex + meh * 0.39, mey + meh * 0.45);
                os->setFontSize(meh * 0.05);
                os->drawText("Overwrite Current Measures", mex + meh * 0.05, mey + meh * 0.65);

                checkBox(&sp->pasteOverwrite, mex + mew * 0.8, mey + meh * 0.63, mew * 0.1, meh * 0.1);

                u32Input(&sp->measureEditStart, mex + mew * 0.6, mey + meh * 0.25, mew * 0.3, meh * 0.1);
                u32Input(&sp->measureEditEnd, mex + mew * 0.6, mey + meh * 0.44, mew * 0.3, meh * 0.1);

                bool activate = false;

                if(keyPressedOnce(os->KEY_ENTER)){
                    activate = true;
                }

                if(inBounds(os->mousePosition, mex, mey + meh * 0.8, mew, meh * 0.12)){
                    os->setColor2D(1, 1, 1, 0.9);
                    os->setStrokeSize(meh * 0.02);
                    os->drawRectangle(mex, mey + meh * 0.8, mew, meh * 0.12);
                    if(gui->leftMouseClickedOnce){
                        activate = true;
                    }
                }

                if(activate){
                    if(sp->measureEditEnd > sp->measureEditStart && sp->measureEditStart <= comp->totalMeasures){
                        if(sp->measureEditStart > 0){
                            sp->measureEditStart--;
                        }
                        if(sp->measureEditEnd > 0){
                            sp->measureEditEnd--;
                        }
                    }

                    pasteMeasures(sp->measureEditStart, sp->measureEditEnd, sp->pasteOverwrite);
                    
                    sp->measureEdit = false;
                    sp->measureEditMode = MEASURE_EDIT_MODE_SELECT;
                }

                break;
            }
        }

        if(keyPressedOnce(os->KEY_ESCAPE)){
            sp->measureEdit = false;
        }
    }
}

static void runCreateCompositionState(){
    SynthComposition* comp = &sp->currentComposition;

    if(sp->compositionSavedMessage){
        os->setColor2D(0, 0, 0, 1);
        os->setFontSize(PCT1V(0.05));
        centeredText("Composition Saved", PCT1V(0.3), 0, os->windowResolution.x);
        if(button("OK", PCT4(0.45, 0.45, 0.1, 0.1))){
            sp->compositionSavedMessage = false;
        }
        return;
    }else if(sp->compostionNameTakenMessage){
        os->setColor2D(0, 0, 0, 1);
        os->setFontSize(PCT1V(0.05));
        centeredText("An composition with this name already exists.", PCT1V(0.25), 0, os->windowResolution.x);
        centeredText("Overwrite it?", PCT1V(0.35), 0, os->windowResolution.x);
        if(button("OK", PCT4(0.35, 0.5, 0.1, 0.1))){
            if(saveInstrument(sp->currentInst, true)){
                sp->compositionSavedMessage = true;
            }
            sp->compostionNameTakenMessage = false;
        }
        if(button("Cancel", PCT4(0.55, 0.5, 0.1, 0.1))){
            sp->compostionNameTakenMessage = false;
        }

        return;
    }else if(sp->wavExportedMessage){
        os->setColor2D(0, 0, 0, 1);
        os->setFontSize(PCT1V(0.05));
        os->buildVariableString(sp->newCompositionFile, "%s%s%s", os->pathToApplication, comp->name, ".wav");
        centeredText("WAV file exported to", PCT1V(0.25), 0, os->windowResolution.x);
        centeredText(sp->newCompositionFile, PCT1V(0.36), 0, os->windowResolution.x);
        if(button("OK", PCT4(0.45, 0.5, 0.1, 0.1))){
            sp->wavExportedMessage = false;
        }
        return;
    }

    handleCompositionPlayback();    

    f32 instrumentPanelTop = 0.25;
    f32 instrumentPanelHeight = 0.165;

    f32 panelWidth = 0.22;
    f32 measureGraphTop = 0.16;
    f32 measureGraphWidth = 1 - panelWidth;
    f32 measureGraphHeight = 1 - measureGraphTop;
    f32 graphCPHeight = measureGraphHeight * 0.1;

    if(inBounds(os->mousePosition, PCT4(0, 0, panelWidth, 1 - measureGraphTop))){
        f32 scrollBottom = -((f32)(sp->currentComposition.totalPercussionSets + sp->currentComposition.totalInstruments) - 1) * 1.19;
        sp->scrollDelta += os->mouseScrollDelta;
        if(sp->scrollDelta > 0) sp->scrollDelta = 0;
        if(sp->scrollDelta < scrollBottom) sp->scrollDelta = scrollBottom;
    }
    f32 sd = ((f32)sp->scrollDelta / os->windowResolution.y) * 100;
    f32 inPanSpace = sd + instrumentPanelTop;
    f32 inPanTop = 0.2;

    os->setColor2D(0.5, 0.6, 0.7, 1);
    os->fillRectangle(PCT4(0, 0, 1, 1));

    renderMeasureGraph(PCT4(panelWidth, measureGraphTop, measureGraphWidth, measureGraphHeight));
    renderGraphControlPanel(PCT4(panelWidth, measureGraphTop - graphCPHeight, measureGraphWidth, graphCPHeight));

    for(u32 i = 0; i < comp->totalPercussionSets; i++){
        f32 yp = i * instrumentPanelHeight + inPanSpace;
        if(yp > inPanTop){
            os->setFontSize(PCT1V(0.03));
            os->setStrokeSize(PCT1V(0.006));
            os->setColor2D(0.7, 0.7, 0.7, 1);
            os->fillRectangle(PCT4(0.01, yp, 0.2, 0.15));
            os->setColor2D(0.3, 0.3, 0.3, 1);
            os->drawRectangle(PCT4(0.01, yp, 0.2, 0.15));
            os->drawLine(PCT4(0.22, yp + 0.15, 1, yp + 0.15));
            s8 num[8];
            os->buildVariableString(num, "%i", i + 1);
            os->drawText(num, PCT2(0.015, yp + 0.01));
            os->drawText(sp->currentComposition.percussionSets[i].name, PCT2(0.04, yp + 0.01));
            if(button("X", PCT4(0.18, yp + 0.01, 0.025, 0.035))){
                for(u32 j = i; j < sp->currentComposition.totalPercussionSets - 1; j++){
                    sp->currentComposition.percussionSets[j] = sp->currentComposition.percussionSets[j + 1];
                }
                sp->currentComposition.totalPercussionSets--;
                i--;
            }

            if(inBounds(os->mousePosition, PCT4(0.22, yp, 0.88, 0.15))){
                os->setColor2D(1, 0, 0, 0.5);
                os->fillRectangle(PCT4(0.22, yp, 0.88, 0.15));
                os->setFontSize(PCT1V(0.04));
                os->setColor2D(1, 1, 1, 1);
                os->drawText("Click to Edit Sequence", PCT2(0.23, yp + 0.05));
                if(gui->leftMouseClickedOnce){
                    sp->previousState = sp->state;
                    sp->currentPercIndex = i;
                    sp->state = EDIT_PERCUSSION_SET_STATE;
                    sp->canEditSequence = false;
                }
            }

            if(button("^", PCT4(0.015, yp + 0.05, 0.03, 0.04))){
                if(i > 0){
                    SynthPercussionSet ti = comp->percussionSets[i - 1];
                    comp->percussionSets[i - 1] = comp->percussionSets[i];
                    comp->percussionSets[i] = ti;
                }
            }
            if(button("v", PCT4(0.015, yp + 0.095, 0.03, 0.04))){
                if(i < comp->totalPercussionSets - 1){
                    SynthPercussionSet ti = comp->percussionSets[i + 1];
                    comp->percussionSets[i + 1] = comp->percussionSets[i];
                    comp->percussionSets[i] = ti;
                }
            }
        }
    }

    for(u32 i = 0; i < comp->totalInstruments; i++){
        f32 yp = (i + comp->totalPercussionSets) * instrumentPanelHeight + inPanSpace;
        if(yp > inPanTop){
            os->setFontSize(PCT1V(0.03));
            os->setStrokeSize(PCT1V(0.006));
            os->setColor2D(0.7, 0.7, 0.7, 1);
            os->fillRectangle(PCT4(0.01, yp, 0.2, 0.15));
            os->setColor2D(0, 0, 0, 1);
            os->drawRectangle(PCT4(0.01, yp, 0.2, 0.15));
            os->drawLine(PCT4(0.22, yp + 0.15, 1, yp + 0.15));
            s8 num[8];
            os->buildVariableString(num, "%i", i + 1);
            os->drawText(num, PCT2(0.015, yp + 0.01));
            os->drawText(sp->currentComposition.instruments[i].name, PCT2(0.04, yp + 0.01));
            if(button("Edit", PCT4(0.014, yp + 0.055, 0.04, 0.08))){
                sp->oscillatorIndex = 0;
                sp->currentInst = &sp->currentComposition.instruments[i];
                os->buildVariableString(sp->newInstrumentName, "%s", sp->currentInst->name);
                sp->previousState = sp->state;
                sp->state = CREATE_INSTRUMENT_STATE;
            }
            if(button("X", PCT4(0.18, yp + 0.01, 0.025, 0.035))){
                for(u32 j = i; j < sp->currentComposition.totalInstruments - 1; j++){
                    sp->currentComposition.instruments[j] = sp->currentComposition.instruments[j + 1];
                }
                sp->currentComposition.totalInstruments--;
                i--;
                continue;
            }
            if(inBounds(os->mousePosition, PCT4(0.22, yp, 0.88, 0.15))){
                os->setColor2D(0, 0, 1, 0.5);
                os->fillRectangle(PCT4(0.22, yp, 0.88, 0.15));
                os->setFontSize(PCT1V(0.04));
                os->setColor2D(1, 1, 1, 1);
                os->drawText("Click to Edit Sequence", PCT2(0.23, yp + 0.05));
                if(gui->leftMouseClickedOnce){
                    sp->currentInst = &sp->currentComposition.instruments[i];
                    sp->currentInstIndex = i;
                    sp->previousState = sp->state;
                    sp->state = EDIT_TRACK_STATE;
                    sp->canEditSequence = false;
                }
            }

            f32 slx = 0.128;
            f32 sly = yp + 0.08;
            f32 slw = 0.015; 
            f32 slh = 0.03;
            f32 sll = 0.07;

            os->setFontSize(PCT1V(0.02));
            os->setColor2D(0, 0, 0, 1);
            os->drawText("Vol", PCT2(slx - 0.028, sly - 0.013));
            os->drawText("Pan", PCT2(slx - 0.031, sly + 0.025));

            horizontalSlider(PCT4(slx, sly, slw, slh), PCT1H(sll), &sp->currentComposition.instruments[i].volume);
            horizontalSlider(PCT4(slx, sly + 0.04, slw, slh), PCT1H(sll), &sp->currentComposition.instruments[i].pan);

            if(button("^", PCT4(0.06, yp + 0.045, 0.03, 0.02))){
                if(i > 0){
                    SynthInstrument ti = comp->instruments[i - 1];
                    comp->instruments[i - 1] = comp->instruments[i];
                    comp->instruments[i] = ti;

                    for(u32 j = 0; j < comp->totalNotes[i]; j++){
                        sp->tempNoteBuffer[j] = comp->notes[i][j];
                    }   
                    for(u32 j = 0; j < comp->totalNotes[i - 1]; j++){
                       comp->notes[i][j] = comp->notes[i - 1][j];
                       comp->notes[i][j].instrument = &comp->instruments[i];
                    } 
                    for(u32 j = 0; j < comp->totalNotes[i]; j++){
                        comp->notes[i - 1][j] = sp->tempNoteBuffer[j];
                        comp->notes[i - 1][j].instrument = &comp->instruments[i - 1];
                    } 

                    u32 t = comp->totalNotes[i];
                    comp->totalNotes[i] = comp->totalNotes[i - 1];
                    comp->totalNotes[i - 1] = t;

                    for(u32 j = 0; j < comp->totalPercussionSets; j++){
                        for(u32 l = 0; l < comp->percussionSets[j].totalInstruments; l++){
                            u32 ind = comp->percussionSets[j].instrumentIndices[l];
                            if(ind == i){
                                ind = i - 1;
                            }else if(i == i - 1){
                                ind = i;
                            }
                        }
                    }
                }
            }
            if(button("v", PCT4(0.06, yp + 0.07, 0.03, 0.02))){
                if(i < comp->totalInstruments - 1){
                    SynthInstrument ti = comp->instruments[i + 1];
                    comp->instruments[i + 1] = comp->instruments[i];
                    comp->instruments[i] = ti;

                    for(u32 j = 0; j < comp->totalNotes[i]; j++){
                        sp->tempNoteBuffer[j] = comp->notes[i][j];
                    }   
                    for(u32 j = 0; j < comp->totalNotes[i + 1]; j++){
                       comp->notes[i][j] = comp->notes[i + 1][j];
                       comp->notes[i][j].instrument = &comp->instruments[i];
                    } 
                    for(u32 j = 0; j < comp->totalNotes[i]; j++){
                        comp->notes[i + 1][j] = sp->tempNoteBuffer[j];
                        comp->notes[i + 1][j].instrument = &comp->instruments[i + 1];
                    } 

                    u32 t = comp->totalNotes[i];
                    comp->totalNotes[i] = comp->totalNotes[i + 1];
                    comp->totalNotes[i + 1] = t;

                    for(u32 j = 0; j < comp->totalPercussionSets; j++){
                        for(u32 l = 0; l < comp->percussionSets[j].totalInstruments; l++){
                            u32 ind = comp->percussionSets[j].instrumentIndices[l];
                            if(ind == i){
                                ind = i + 1;
                            }else if(i == i + 1){
                                ind = i;
                            }
                        }
                    }
                }
            }

            if(button("", PCT4(0.06, yp + 0.095, 0.03, 0.02))){
                comp->instruments[i].muted = !comp->instruments[i].muted;
            }

            if(button("", PCT4(0.06, yp + 0.12, 0.03, 0.02))){
                comp->instruments[i].solo = !comp->instruments[i].solo;
                if(!comp->instruments[i].solo){
                    bool s = false;
                    for(u32 j = 0; j < comp->totalInstruments; j++){
                        if(comp->instruments[i].solo){
                            s = true; 
                            break;
                        }
                    }
                    comp->instrumentSolo = s;
                }else{
                    comp->instrumentSolo = true;
                }
            }

            if(comp->instruments[i].muted){
                os->setColor2D(1, 0, 0, 1);
            }else{
                os->setColor2D(0, 0, 0, 1);
            }
            os->setFontSize(PCT1V(0.02));
            os->drawText("M", PCT2(0.07, yp + 0.093));

            if(comp->instruments[i].solo){
                os->setColor2D(1, 0, 0, 1);
            }else{
                os->setColor2D(0, 0, 0, 1);
            }
            os->setFontSize(PCT1V(0.02));
            os->drawText("S", PCT2(0.07, yp + 0.117));
        }
    }

    os->setColor2D(0.5, 0.6, 0.7, 1);
    os->fillRectangle(PCT4(0, 0.2, 0.212, 0.045));

    handleMeasureEditor(PCT4(panelWidth, measureGraphTop, measureGraphWidth, measureGraphHeight));

    if(button("Save", PCT4(0.51, 0.01, 0.1, 0.05))){
        if(*sp->currentComposition.name){
            if(saveComposition(&sp->currentComposition, false)){
                sp->compositionSavedMessage = true;
            }else{
                sp->compostionNameTakenMessage = true;
            }
        }
    }

    if(button("Export to WAV", PCT4(0.73, 0.01, 0.1, 0.05))){
        u32 nlen = getLength(sp->currentComposition.name); 
        if(nlen){
            os->stopAudioStream();

            sp->totalNotesActive = 0;
            for(u32 i = 0; i < comp->totalInstruments; i++){
                comp->notesPlayed[i] = 0;
                comp->playCursor = 0;
            }
            u32 headerSize = 44;
            u32 totalSamples = comp->samplesPerSecond * comp->lengthInSeconds;
            u32 compSize = totalSamples * comp->channels * comp->bytesPerSample;
            u32 fileSize = headerSize + compSize; 
            u8* filePtr = (u8*)os->allocateMemory(fileSize);
            u8* wptr = filePtr;

            WI_PTR(wptr, 'R', s8);
            WI_PTR(wptr, 'I', s8);
            WI_PTR(wptr, 'F', s8);
            WI_PTR(wptr, 'F', s8);
            WI_PTR(wptr, fileSize, u32);
            WI_PTR(wptr, 'W', s8);
            WI_PTR(wptr, 'A', s8);
            WI_PTR(wptr, 'V', s8);
            WI_PTR(wptr, 'E', s8);
            WI_PTR(wptr, 'f', s8);
            WI_PTR(wptr, 'm', s8);
            WI_PTR(wptr, 't', s8);
            WI_PTR(wptr, ' ', s8);
            WI_PTR(wptr, 16, u32);
            WI_PTR(wptr, 1, u16);
            WI_PTR(wptr, comp->channels, u16);
            WI_PTR(wptr, comp->samplesPerSecond, u32);
            WI_PTR(wptr, comp->samplesPerSecond * comp->channels * comp->bytesPerSample, u32);
            WI_PTR(wptr, comp->bytesPerSample * comp->channels, u16);
            WI_PTR(wptr, comp->bytesPerSample * 8, u16);
            WI_PTR(wptr, 'd', s8);
            WI_PTR(wptr, 'a', s8);
            WI_PTR(wptr, 't', s8);
            WI_PTR(wptr, 'a', s8);
            WI_PTR(wptr, compSize, u32);
            for(u32 i = 0; i < totalSamples; i++){
                f32 t = (f32)i / (f32)comp->samplesPerSecond;
                for(u32 j = 0; j < comp->totalInstruments; j++){
                    for(u32 l = comp->notesPlayed[j]; l < comp->totalNotes[j]; l++){
                        SynthNote* sn = &comp->notes[j][l];
                        if(t >= sn->onTime){
                            SynthNote n = {};
                            n.instrument = &comp->instruments[j];
                            n.frequency = sn->frequency;
                            n.onTime = t;
                            n.offTime = n.onTime + (sn->offTime - sn->onTime);
                            n.key = sn->key;
                            
                            sp->activeNotes[sp->totalNotesActive] = n;
                            sp->totalNotesActive++;

                            comp->notesPlayed[j]++;
                        }
                    }
                }

                f32 l = 0;
                f32 r = 0;
                getNoiseValue2(t, &l, &r);
                WI_PTR(wptr, l * 32767, s16);
                WI_PTR(wptr, r * 32767, s16);
            }
            os->buildVariableString(sp->newCompositionFile, "%s%s%s", os->pathToApplication, sp->currentComposition.name, ".wav");

            os->createFile(sp->newCompositionFile, filePtr, fileSize, false);
            os->freeMemory(filePtr);

            sp->totalNotesActive = 0;
            for(u32 i = 0; i < comp->totalInstruments; i++){
                comp->notesPlayed[i] = 0;
                comp->playCursor = 0;
            }
            os->startAudioStream();

            sp->wavExportedMessage = true;
        }   
    }

    if(button("Edit Audio Settings", PCT4(0.84, 0.01, 0.1, 0.05))){
        sp->previousState = CREATE_COMPOSITION_STATE;
        sp->state = EDIT_AUDIO_SETTINGS_STATE;
    }

    if(button("Load", PCT4(0.62, 0.01, 0.1, 0.05))){
        os->buildVariableString(sp->newCompositionFile, "%s%s", os->pathToApplication, "compositions/*");
        os->getListOfFilesInDirectory(sp->newCompositionFile, sp->listBuffer, &sp->listLength);
        sp->previousState = sp->state;
        sp->state = LOAD_COMPOSITION_STATE;
    }

    if(button("Add Instrument Track", PCT4(0.01, 0.125, 0.20, 0.05))){
        sp->currentComposition.instruments[sp->currentComposition.totalInstruments] = defaultInstrument();
        sp->currentComposition.totalInstruments++;
    }
    if(button("Add Percussion Track", PCT4(0.01, 0.18, 0.20, 0.05))){
        u32 idx = sp->currentComposition.totalPercussionSets;
        sp->currentComposition.percussionSets[idx] = {};
        copyString(sp->currentComposition.percussionSets[idx].name, "Drums");
        sp->currentComposition.totalPercussionSets++;
    }

    textInput(sp->currentComposition.name, PCT4(0.3, 0.01, 0.2, 0.05));

    os->setFontSize(PCT1V(0.0333));
    os->setColor2D(0, 0, 0, 1);
    os->drawText("Composition Name", PCT2(0.13, 0.01));
}

static void runLoadCompositionState(){
    os->setColor2D(0.7, 0.8, 0.9, 1);
    os->fillRectangle(PCT4(0, 0, 1, 1));

    s8* c = sp->listBuffer;
    s8* d = sp->newCompositionName;
    u32 ctr = 0;
    os->setColor2D(0, 0, 0, 1);
    os->setFontSize(PCT1V(0.05));
    while(*c){
        if(*c == '\n'){
            *d = 0;
            f32 yp = 0.15 + 0.07 * ctr - sp->loadScreenScrollY;
            centeredText(sp->newCompositionName, PCT1V(yp), PCT1H(0), PCT1H(1));
            
            if(inBounds(os->mousePosition, PCT4(0, yp, 1, 0.07))){
                os->setStrokeSize(PCT1V(0.01));
                os->drawRectangle(PCT4(0.2, yp, 0.6, 0.07));
                if(gui->leftMouseReleased){
                    loadComposition(sp->newCompositionName);
                }
            }

            d = sp->newCompositionName;
            ctr++;
        }else{
            *d++ = *c;
        }

        c++;
    }

    os->setColor2D(0.5, 0.6, 0.7, 1);
    os->fillRectangle(PCT4(0, 0, 0.2, 1));
    os->fillRectangle(PCT4(0.8, 0, 0.2, 1));
    os->fillRectangle(PCT4(0, 0, 1, 0.1));
    os->fillRectangle(PCT4(0, 0.8, 1, 0.2));

    if(button("Cancel", PCT4(0.6, 0.85, 0.2, 0.1))){
        sp->state = sp->previousState;
    }

    sp->loadScreenScrollY -= os->mouseScrollDelta * 0.1;
    sp->loadScreenScrollY = clamp(sp->loadScreenScrollY, 0, (ctr - 1) * 0.07);
}

static f32 convertMusicTimeToXCoordinate(f32 t, f32 minX, f32 maxX){
    SynthComposition* comp = &sp->currentComposition;
    f32 scl = sp->beatWidth / (os->windowResolution.x * 0.025);
    // return map(t * scl, 0, sp->songInitialLength, minX + sp->scrollX, maxX + sp->scrollX);
    return map(t * scl, 0, sp->songInitialLength, minX + sp->scrollX, maxX + sp->scrollX);
}

static void runEditTrackState(){
    SynthInstrument* inst = sp->currentInst;
    SynthComposition* comp = &sp->currentComposition;

    u32 idx = sp->currentInstIndex;
    f32 mgy = 0.1;
    f32 mgx = 0.2;
    f32 mgw = 1 - mgx;
    f32 mgh = 1 - mgy;
    f32 keyT = mgy + 0.093;
    f32 keyH = sp->beatWidth * mgw * 0.001;
    f32 keyW = comp->totalBeats * (sp->beatWidth / os->windowResolution.x);
    f32 sx = sp->scrollX / os->windowResolution.x;
    f32 scl = sp->beatWidth / (os->windowResolution.x * 0.025);
    f32 fx = PCT1H(mgx); 
    f32 fw = PCT1H(mgx + mgw);
    keyW += sx;

    os->setColor2D(0.5, 0.6, 0.7, 1);
    os->fillRectangle(0, 0, PCT2(mgx, 1));

    if(inBounds(os->mousePosition, PCT4(0, keyT, mgx, mgh))){
        f32 pmw = sp->beatWidth;

        f32 mp = os->mousePosition.y - PCT1V(keyT) - PCT1V(sp->scrollY);
        f32 pct = map(mp, 0, PCT1V(keyH * 88), 0, 1);
        sp->scrollY -= (f32)os->mouseScrollDelta * 8 * 88 * mgw * 0.001 * pct;
        sp->scrollY = sp->scrollY > 0 ? 0 : sp->scrollY;
        sp->beatWidth += os->mouseScrollDelta * 8;
        sp->beatWidth = clamp(sp->beatWidth, 0.01 * PCT1H(mgw), PCT1H(mgw));
    }
    if(inBounds(os->mousePosition, PCT4(mgx, keyT, mgw, mgh))){
        f32 mp = os->mousePosition.y - PCT1V(keyT) - PCT1V(sp->scrollY);
        f32 pct = map(mp, 0, PCT1V(keyH * 88), 0, 1);
        sp->scrollY -= (f32)os->mouseScrollDelta * 8 * 88 * mgw * 0.001 * pct;
        sp->scrollY = sp->scrollY > 0 ? 0 : sp->scrollY;
    }
    if(os->mouseButtons[os->MOUSE_BUTTON_MIDDLE] && 
          inBounds(os->mousePosition, PCT4(0, mgy, 1, mgh))){
        f32 dif = os->mousePosition.y - gui->previousMousePosition.y;
        dif *= 0.01;
        sp->scrollY += dif;
        sp->scrollY = clamp(sp->scrollY, -keyH * 87, 0);
        
    }
    sp->scrollY = clamp(sp->scrollY, -keyH * 87, 0);

    handleCompositionPlayback();

    if(gui->activeInput == (u32)-1){
        recieveNotesFromKeyboard();
    }

    sp->keyboardSprite.rotation = HALF_PI;
    f32 kw = PCT1V(keyH * 88);
    f32 kh = PCT1H(mgx);
    f32 kx = PCT1H(mgx) * 0.5 - kw * 0.5;
    f32 ky = PCT1V(keyT + keyH * 44 + sp->scrollY) - kh * 0.5;
    os->renderSprite2D(&sp->keyboardSprite, kx, ky, kw, kh);

    os->setColor2D(0.5, 0.6, 0.7, 1);
    os->fillRectangle(PCT4(0, 0, mgx, keyT));
    os->setColor2D(0, 0, 0, 1);
    os->drawLine(PCT4(0, keyT, mgx, keyT));

    renderGraphControlPanel(PCT4(mgx, 0, mgw, mgy));
    renderMeasureGraph(PCT4(mgx, mgy, mgw, mgh));

    if(button("", PCT4(0.7, 0.022, 0.03, 0.055))){
        sp->recordingInstrument = !sp->recordingInstrument;
    }

    os->setColor2D(0.25 + sp->recordingInstrument * 0.6, 0, 0, 1);
    os->fillEllipse(PCT4(0.7 + 0.015, 0.022 + 0.0275, 0.012, 0.0215));

    if(button("Back", PCT4(0.01, 0.05, 0.04, 0.05))){
        SynthposerState t = sp->state;
        sp->state = sp->previousState;
        sp->previousState = t;
        
    }

    if(button("Clear", PCT4(0.01, 0.105, 0.04, 0.05))){
        comp->totalNotes[idx] = 0;
    }

    s8* dmstr[2] = {"Delete Mode: Free", "Delete Mode: Click"};
    s8* onlm[4] = {"On Lock: Free", "On Lock: Measure", "On Lock: Beat", "On Lock: Sub-Beat"};
    s8* oflm[4] = {"Off Lock: Free", "Off Lock: Measure", "Off Lock: Beat", "Off Lock: Sub-Beat"};
    toggleSwitch(dmstr, (u32*)&sp->deleteMode, 2, PCT4(0.1, 0.045, 0.07, 0.04));
    toggleSwitch(onlm, (u32*)&sp->onLockType, 4, PCT4(0.1, 0.095, 0.07, 0.04));
    toggleSwitch(oflm, (u32*)&sp->offLockType, 4, PCT4(0.1, 0.145, 0.07, 0.04));

    for(u32 j = 0; j < sp->totalNotesActive; j++){
        SynthNote* n = &sp->activeNotes[j];
        f32 alph = 0.3;

        if(n->offTime == 0 || os->getAudioStreamTime() < n->offTime){
            alph = 0.9;
        }
        if(n->key & 1){
            os->setColor2D(1, 0, 0, alph);
        }else{
            os->setColor2D(0, 0, 1, alph);
        }

        f32 pny = keyT + n->key * keyH + sp->scrollY;
        f32 pnh = keyH;
        if(pny + pnh < keyT){
            continue;
        }else if(pny < keyT){
            pnh = (pny + pnh) - keyT;
            pny = keyT;

        }
        os->fillRectangle(PCT4(0, pny, mgx, keyH));
    }   

    for(u32 i = 0; i < 88; i++){
        f32 ky = keyT + i * keyH + sp->scrollY;
        f32 kh = keyH;

        if(PCT1V(ky) > os->windowResolution.y){
            break;
        }
        
        if(ky + kh < keyT){
            continue;
        }else if(ky < keyT){
            kh = (ky + kh) - keyT;
            ky = keyT;

        }
        
        if(os->mousePosition.y < PCT1V(0.957)){
            if(inBounds(os->mousePosition, PCT4(mgx, ky, keyW, kh))){
                if(gui->leftMouseClickedOnce){
                    sp->newNoteKey = i;

                    if(sp->onLockType == LOCK_TYPE_MEASURE){
                        sp->newNoteStart = convertBeatToMusicTime(sp->mgMouseMeasure, 0, 0);
                    }else if(sp->onLockType == LOCK_TYPE_BEAT){
                        sp->newNoteStart = convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat, 0);
                    }
                    else if(sp->onLockType == LOCK_TYPE_DIVISION){
                        sp->newNoteStart = convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat, sp->mgMouseSubBeat);
                    }else{
                        sp->newNoteStart = sp->mgMouseMusicTime;
                    }
                }
            }else if(inBounds(os->mousePosition, PCT4(0, ky, mgx, kh))){
                if(gui->leftMouseClickedOnce || 
                (os->mouseButtons[os->MOUSE_BUTTON_LEFT] && !inBounds(gui->previousMousePosition, PCT4(0, ky, mgx, kh)))){
                    SynthNote n = {};
                    n.key = i;
                    n.instrument = sp->currentInst;
                    n.frequency = sp->currentKeyboard->frequencies[i];
                    n.offTime = 0;
                    n.onTime = os->getAudioStreamTime();
                    sp->activeNotes[sp->totalNotesActive++] = n;
                }else if(gui->leftMouseReleased){
                    for(u32 j = 0; j < sp->totalNotesActive; j++){
                        if(sp->activeNotes[j].offTime == 0 && sp->activeNotes[j].key == i){
                            sp->activeNotes[j].offTime = os->getAudioStreamTime();
                            break;
                        }
                    }
                }

                os->setColor2D(0, 1, 1, 0.25);
                os->fillRectangle(PCT4(0, ky, mgx, kh));
            }else if(inBounds(gui->previousMousePosition, PCT4(0, ky, mgx, kh))){
                for(u32 j = 0; j < sp->totalNotesActive; j++){
                    if(sp->activeNotes[j].offTime == 0 && sp->activeNotes[j].key == i){
                        sp->activeNotes[j].offTime = os->getAudioStreamTime();
                        break;
                    }
                }
            }
        }

        if(i & 1){
            os->setColor2D(0, 0, 1, 0.5);
        }else{
            os->setColor2D(1, 0, 0, 0.5);
        }
        os->fillRectangle(PCT4(mgx, ky, 1 - mgx, kh));
    }

    for(u32 i = 0; i < comp->totalNotes[idx]; i++){
        SynthNote* sn = &comp->notes[idx][i];

        f32 nx = convertMusicTimeToXCoordinate(sn->onTime, fx, fw) / os->windowResolution.x;
        f32 ny = keyT + sn->key * keyH + sp->scrollY;
        f32 nh = keyH;
        f32 nw = (convertMusicTimeToXCoordinate(sn->offTime, fx, fw) / os->windowResolution.x) - nx;
    
        if(nx + nw < mgx){
            continue;
        }else if(nx < mgx){
            nw -= mgx - nx;
            nx = mgx;
        }

        if(ny + nh < keyT){
            continue;
        }else if(ny < keyT){
            nh -= keyT - ny;
            ny = keyT;
        }

        bool del = false;
        if(os->keys[os->KEY_LEFT_CTRL] && inBounds(os->mousePosition, PCT4(nx, ny, nw, nh))){
            if(sp->deleteMode == DELETE_MODE_FREE){
                if(os->mouseButtons[os->MOUSE_BUTTON_LEFT]){
                    del = true;
                }
            }else{
                if(gui->leftMouseClickedOnce){
                    del = true;
                }
            }
        }

        if(del){
            for(u32 j = i; j < comp->totalNotes[idx] - 1; j++){
                comp->notes[idx][j] = comp->notes[idx][j + 1];
            }
            i--;
            comp->totalNotes[idx]--;
            continue;
        }
        
        os->setColor2D(0, 0.5, 0, 1);
        os->fillRectangle(PCT4(nx, ny, nw, nh));
        os->setColor2D(0, 0, 0, 1);
        os->drawRectangle(PCT4(nx, ny, nw, nh));
        
    }

    if(sp->canEditSequence){
        if(os->mouseButtons[os->MOUSE_BUTTON_LEFT]){
            os->setColor2D(0, 1, 0, 1);
            f32 kx = convertMusicTimeToXCoordinate(sp->newNoteStart, fx, fw);
            f32 ky = keyT + sp->newNoteKey * keyH + sp->scrollY;
            f32 kw = 0;

            if(sp->offLockType == LOCK_TYPE_MEASURE){
                f32 t = convertMusicTimeToXCoordinate(convertBeatToMusicTime(sp->mgMouseMeasure + 1, 0, 0), fx, fw);
                kw = t - kx;
            }else if(sp->offLockType == LOCK_TYPE_BEAT){
                f32 t = convertMusicTimeToXCoordinate(convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat + 1, 0), fx, fw);
                kw = t - kx;
            }else if(sp->offLockType == LOCK_TYPE_DIVISION){
                f32 t = convertMusicTimeToXCoordinate(convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat, sp->mgMouseSubBeat + 1), fx, fw);
                kw = t - kx;
            }else{
                kw = os->mousePosition.x - kx;
            }

            os->fillRectangle(kx, ky * os->windowResolution.y, kw, keyH * os->windowResolution.y);

        }else if(gui->leftMouseReleased){
            if(sp->newNoteKey != (u32)-1 && 
               sp->mgMouseMusicTime > sp->newNoteStart){
                SynthNote n = {};
                n.frequency = sp->currentKeyboard->frequencies[sp->newNoteKey];
                n.key = sp->newNoteKey;

                f32 nemt = 0;
                if(sp->offLockType == LOCK_TYPE_MEASURE){
                    nemt = convertBeatToMusicTime(sp->mgMouseMeasure + 1, 0, 0);
                }else if(sp->offLockType == LOCK_TYPE_BEAT){
                    nemt = convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat + 1, 0);
                }else if(sp->offLockType == LOCK_TYPE_DIVISION){
                    nemt = convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat, sp->mgMouseSubBeat + 1);
                }else{
                    nemt = sp->mgMouseMusicTime;
                }

                n.onTime = sp->newNoteStart;
                n.offTime = nemt;
                n.instrument = inst;
                insertNote(&n, idx);
            }    
        }
    }
    
    if(!os->mouseButtons[os->MOUSE_BUTTON_LEFT] &&
       !inBounds(os->mousePosition, PCT4(mgx, keyT, mgw, keyH))){
        sp->newNoteKey = -1;
        sp->newNoteStart = -1;
    }

    handleMeasureEditor(PCT4(mgx, mgy, mgw, mgh));

    if(sp->measureEdit || os->keys[os->KEY_LEFT_CTRL] || os->keys[os->KEY_ALT]){
        sp->canEditSequence = false;
    }else{
        if(!sp->measureEdit && !os->mouseButtons[os->MOUSE_BUTTON_LEFT]){
            sp->canEditSequence = true;
        }
    }
}
  
static void runEditPercussionSetState(){
    SynthComposition* comp = &sp->currentComposition;
    SynthPercussionSet* ps = &comp->percussionSets[sp->currentPercIndex];

    f32 mgy = 0.1;
    f32 mgx = 0.2;
    f32 mgw = 1 - mgx;
    f32 mgh = 1 - mgy;
    f32 keyT = mgy + 0.093;
    f32 keyW = comp->totalBeats * (sp->beatWidth / os->windowResolution.x);
    f32 sx = sp->scrollX / os->windowResolution.x;
    f32 scl = sp->beatWidth / (os->windowResolution.x * 0.025);
    f32 boxH = (sp->beatWidth / os->windowResolution.x) * 4;
    f32 fx = PCT1H(mgx); 
    f32 fw = PCT1H(mgx + mgw);
    keyW += sx;

    os->setColor2D(0.5, 0.6, 0.7, 1);
    os->fillRectangle(PCT4(0, 0, mgx, 1));

    if(inBounds(os->mousePosition, PCT4(mgx, keyT, mgw, mgh))){
        f32 mp = os->mousePosition.y - PCT1V(keyT) - PCT1V(sp->scrollY);
        f32 pct = map(mp, 0, PCT1V(boxH * ps->totalInstruments), 0, 1);
        pct = clamp(pct, 0, 1);
        sp->scrollY -= (f32)os->mouseScrollDelta * 8 * ps->totalInstruments * mgw * 0.001 * pct;
    }
    if(inBounds(os->mousePosition, PCT4(0, mgy, 1, mgh))){
        if(os->mouseButtons[os->MOUSE_BUTTON_MIDDLE]){
            f32 dif = os->mousePosition.y - gui->previousMousePosition.y;
            dif *= 0.01;
            sp->scrollY += dif;
        }
    }
    sp->scrollY = clamp(sp->scrollY, -boxH * (ps->totalInstruments - 1), 0);

    handleCompositionPlayback();
    renderMeasureGraph(PCT4(mgx, mgy, mgw, mgh));
    renderGraphControlPanel(PCT4(mgx, 0, mgw, mgy));

    for(u32 i = 0; i < ps->totalInstruments; i++){
        f32 ky = keyT + i * boxH + sp->scrollY;
        f32 kh = boxH;

        if(PCT1V(ky) > os->windowResolution.y){
            break;
        }
        
        if(ky + kh < keyT){
            continue;
        }else if(ky < keyT){
            kh = (ky + kh) - keyT;
            ky = keyT;
        }

        f32 boxY = keyT + i * boxH;
        os->setColor2D(0.6, 0.7, 0.8, 1);
        os->fillRectangle(PCT4(0, ky, mgx * 0.99, kh));
        os->setColor2D(0, 0, 0, 1);
        os->setStrokeSize(PCT1H(mgx * 0.01));
        os->drawRectangle(PCT4(0, ky, mgx * 0.99, kh));

        if(i & 1){
            os->setColor2D(0, 0, 1, 0.25);
        }else{
            os->setColor2D(1, 0, 0, 0.25);
        }
        os->fillRectangle(PCT4(mgx, ky, keyW, kh));

        if(inBounds(os->mousePosition, PCT4(mgx, ky, keyW, kh))){
            if(gui->leftMouseClickedOnce){
                sp->newNoteKey = i;

                if(sp->onLockType == LOCK_TYPE_MEASURE){
                    sp->newNoteStart = convertBeatToMusicTime(sp->mgMouseMeasure, 0, 0);
                }else if(sp->onLockType == LOCK_TYPE_BEAT){
                    sp->newNoteStart = convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat, 0);
                }else if(sp->onLockType == LOCK_TYPE_DIVISION){
                    sp->newNoteStart = convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat, sp->mgMouseSubBeat);
                }else{
                    sp->newNoteStart = sp->mgMouseMusicTime;
                }
            }
        }

        if(kh != boxH){
            continue;
        }

        if(kh < 0.1){
            continue;
        }

        os->setColor2D(0, 0, 0, 1);
        os->setFontSize(PCT1V(0.025));
        os->drawText(comp->instruments[ps->instrumentIndices[i]].name, PCT2(0.001, boxY + sp->scrollY));

        os->setFontSize(PCT1V(0.02));
        os->drawText("Vol", PCT2(mgx * 0.15, boxY + sp->scrollY + 0.035));
        os->drawText("Pan", PCT2(mgx * 0.13, boxY + sp->scrollY + 0.07));

        horizontalSlider(PCT4(mgx * 0.3, boxY + sp->scrollY + 0.045, 0.01, 0.02), PCT1H(0.07), &sp->currentComposition.instruments[ps->instrumentIndices[i]].volume);
        horizontalSlider(PCT4(mgx * 0.3, boxY + sp->scrollY + 0.08, 0.01, 0.02), PCT1H(0.07), &sp->currentComposition.instruments[ps->instrumentIndices[i]].pan);

        if(button("X", PCT4(mgx * 0.89, boxY + sp->scrollY + 0.01,  0.015,  0.03))){
            for(u32 j = i; j < ps->totalInstruments - 1; j++){
                ps->instrumentIndices[j] = ps->instrumentIndices[j + 1];
            }
            ps->totalInstruments--;
            i--;
            return;
        }


        if(keyPressedOnce(sp->currentKeyboard->keys[i])){
            SynthNote n = {};
            n.instrument = &comp->instruments[ps->instrumentIndices[i]];
            n.key = i;
            n.onTime = os->getAudioStreamTime();
            n.offTime = n.onTime + ps->duration[i];
            n.frequency = ps->frequency[i];
            sp->activeNotes[sp->totalNotesActive++] = n;
        }
    }

    for(u32 pi = 0; pi < ps->totalInstruments; pi++){
        u32 idx = ps->instrumentIndices[pi];
        for(u32 i = 0; i < comp->totalNotes[idx]; i++){
            SynthNote* sn = &comp->notes[idx][i];

            f32 nx = convertMusicTimeToXCoordinate(sn->onTime, fx, fw) / os->windowResolution.x;
            f32 ny = keyT + sn->key * boxH + sp->scrollY;
            f32 nh = boxH;
            f32 nw = (convertMusicTimeToXCoordinate(sn->offTime, fx, fw) / os->windowResolution.x) - nx;
        
            if(nx + nw < mgx){
                continue;
            }else if(nx < mgx){
                nw -= mgx - nx;
                nx = mgx;
            }

            if(ny + nh < keyT){
                continue;
            }else if(ny < keyT){
                nh -= keyT - ny;
                ny = keyT;
            }

            bool del = false;
            if(os->keys[os->KEY_LEFT_CTRL] && inBounds(os->mousePosition, PCT4(nx, ny, nw, nh))){
                if(sp->deleteMode == DELETE_MODE_FREE){
                    if(os->mouseButtons[os->MOUSE_BUTTON_LEFT]){
                        del = true;
                    }
                }else{
                    if(gui->leftMouseClickedOnce){
                        del = true;
                    }
                }
            }

            if(del){
                for(u32 j = i; j < comp->totalNotes[idx] - 1; j++){
                    comp->notes[idx][j] = comp->notes[idx][j + 1];
                }
                i--;
                comp->totalNotes[idx]--;
                continue;
            }
            
            os->setColor2D(0, 0.5, 0, 1);
            os->fillRectangle(PCT4(nx, ny, nw, nh));
            os->setColor2D(0, 0, 0, 1);
            os->drawRectangle(PCT4(nx, ny, nw, nh));
            
        }
    }

    bool ib = inBounds(os->mousePosition, PCT4(mgx, keyT, mgw, mgh));

    if(!os->mouseButtons[os->MOUSE_BUTTON_LEFT] && !ib){
        sp->newNoteKey = -1;
        sp->newNoteStart = -1;
    }

    if(sp->measureEdit || !ib || os->keys[os->KEY_LEFT_CTRL] || os->keys[os->KEY_ALT]){
        sp->canEditSequence = false;
    }else{
        if(!sp->measureEdit && !os->mouseButtons[os->MOUSE_BUTTON_LEFT] && ib){
            sp->canEditSequence = true;
        }
    }

    if(sp->canEditSequence && sp->newNoteKey < ps->totalInstruments){
        if(os->mouseButtons[os->MOUSE_BUTTON_LEFT]){
            os->setColor2D(0, 1, 0, 1);
            f32 kx = convertMusicTimeToXCoordinate(sp->newNoteStart, fx, fw);
            f32 ky = keyT + sp->newNoteKey * boxH + sp->scrollY;
            f32 kw = 0;

            if(sp->percussionCustomDuration){
                if(sp->offLockType == LOCK_TYPE_MEASURE){
                    f32 t = convertMusicTimeToXCoordinate(convertBeatToMusicTime(sp->mgMouseMeasure + 1, 0, 0), fx, fw);
                    kw = t - kx;
                }else if(sp->offLockType == LOCK_TYPE_BEAT){
                    f32 t = convertMusicTimeToXCoordinate(convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat + 1, 0), fx, fw);
                    kw = t - kx;
                }else if(sp->offLockType == LOCK_TYPE_DIVISION){
                    f32 t = convertMusicTimeToXCoordinate(convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat, sp->mgMouseSubBeat + 1), fx, fw);
                    kw = t - kx;
                }else{
                    kw = os->mousePosition.x - kx;
                }
            }else{
                
                if(sp->onLockType == LOCK_TYPE_MEASURE){
                    sp->newNoteStart = convertBeatToMusicTime(sp->mgMouseMeasure, 0, 0);
                }else if(sp->onLockType == LOCK_TYPE_BEAT){
                    sp->newNoteStart = convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat, 0);
                }else if(sp->onLockType == LOCK_TYPE_DIVISION){
                    sp->newNoteStart = convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat, sp->mgMouseSubBeat);
                }else{
                    sp->newNoteStart = sp->mgMouseMusicTime;
                }
                kx = convertMusicTimeToXCoordinate(sp->newNoteStart, fx, fw);
                f32 dur = comp->percussionSets[sp->currentPercIndex].duration[sp->newNoteKey];
                f32 t = convertMusicTimeToXCoordinate(sp->newNoteStart + dur, fx, fw);
                kw = t - kx;
            }

            os->fillRectangle(kx, ky * os->windowResolution.y, kw, boxH * os->windowResolution.y);

        }else if(gui->leftMouseReleased){
            if(sp->newNoteKey != (u32)-1){
                SynthNote n = {};
                n.frequency = ps->frequency[sp->newNoteKey];
                n.key = sp->newNoteKey;
                f32 nemt = 0;
                if(sp->percussionCustomDuration){
                    if(sp->offLockType == LOCK_TYPE_MEASURE){
                        nemt = convertBeatToMusicTime(sp->mgMouseMeasure + 1, 0, 0);
                    }else if(sp->offLockType == LOCK_TYPE_BEAT){
                        nemt = convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat + 1, 0);
                    }else if(sp->offLockType == LOCK_TYPE_DIVISION){
                        nemt = convertBeatToMusicTime(sp->mgMouseMeasure, sp->mgMouseBeat, sp->mgMouseSubBeat + 1);
                    }else{
                        nemt = map(os->mousePosition.x - sp->scrollX, fx, fw, 0, comp->lengthInSeconds) / scl;
                        nemt = nemt < 0 ? 0 : nemt;
                    }
                }else{
                    f32 dur = comp->percussionSets[sp->currentPercIndex].duration[sp->newNoteKey];
                    nemt = sp->newNoteStart + dur;
                }
                
                if(nemt > sp->newNoteStart){
                    n.onTime = sp->newNoteStart;
                    n.offTime = nemt;
                    n.instrument = &comp->instruments[ps->instrumentIndices[sp->newNoteKey]];
                    insertNote(&n, ps->instrumentIndices[sp->newNoteKey]);
                }
            }    
        }
    }

    handleMeasureEditor(PCT4(mgx, mgy, mgw, mgh));
    


    if(button("Add Sample", PCT4(0.01, 0.11, 0.06, 0.05))){
        os->buildVariableString(sp->newInstrumentFile, "%s%s", os->pathToApplication, "instruments/percussion/*");

        os->getListOfFilesInDirectory(sp->newInstrumentFile, sp->listBuffer, &sp->listLength);
        sp->state = LOAD_PERCUSSION_SAMPLE_STATE;
    }

    if(button("Clear", PCT4(0.055, 0.05, 0.04, 0.05))){
        for(u32 i = 0; i < ps->totalInstruments; i++){
            comp->totalNotes[ps->instrumentIndices[i]] = 0;
        }
    }

    if(button("Back", PCT4(0.01, 0.05, 0.04, 0.05))){
        sp->state = CREATE_COMPOSITION_STATE;
    }

    checkBox(&sp->percussionCustomDuration, PCT4(0.1, 0.14, 0.015, 0.03));
    s8* dmstr[2] = {"Delete Mode: Free", "Delete Mode: Click"};
    s8* onlm[4] = {"On Lock: Free", "On Lock: Measure", "On Lock: Beat", "On Lock: Sub-Beat"};
    s8* oflm[4] = {"Off Lock: Free", "Off Lock: Measure", "Off Lock: Beat", "Off Lock: Sub-Beat"};
    toggleSwitch(dmstr, (u32*)&sp->deleteMode, 2, PCT4(0.12, 0.035, 0.07, 0.04));
    toggleSwitch(onlm, (u32*)&sp->onLockType, 4, PCT4(0.12, 0.085, 0.07, 0.04));

    if(sp->percussionCustomDuration){
        toggleSwitch(oflm, (u32*)&sp->offLockType, 4, PCT4(0.12, 0.135, 0.07, 0.04));
    }else{
        os->setStrokeSize(PCT1V(0.001));
        os->setColor2D(0, 0, 0, 1);
        os->setFontSize(PCT1V(0.015));
        os->drawRectangle(PCT4(0.12, 0.135, 0.07, 0.04));
        centeredText("Fixed Duration", PCT1V(0.145), PCT1H(0.12), PCT1H(0.19));
    }
}

static void runEditAudioSettingsState(){
    SynthComposition* comp = &sp->currentComposition;

    os->setColor2D(0.5, 0.6, 0.7, 1);
    os->fillRectangle(PCT4(0, 0, 1, 1));

    if(u32Input(&comp->samplesPerSecond, PCT4(0.55, 0.25, 0.08, 0.05))){
        comp->samplesPerSecond = clamp(comp->samplesPerSecond, 1, 48000);
    }   

    bool mono = comp->channels == 1;
    bool stereo = comp->channels == 2;
    bool b8 = comp->bytesPerSample == 1;
    bool b16 = comp->bytesPerSample == 2;
    if(checkBox(&mono, PCT4(0.4, 0.35, 0.03, 0.05))){
        comp->channels = 1;
    }
    if(checkBox(&stereo, PCT4(0.645, 0.35, 0.03, 0.05))){
        comp->channels = 2;
    }
    if(checkBox(&b8, PCT4(0.4, 0.45, 0.03, 0.05))){
        comp->bytesPerSample = 1;
    }
    if(checkBox(&b16, PCT4(0.645, 0.45, 0.03, 0.05))){
        comp->bytesPerSample = 2;
    }

    os->setColor2D(0, 0, 0, 1);
    os->setFontSize(PCT1V(0.05));
    os->drawText("Sample Rate", PCT2(0.37, 0.25));
    os->drawText("Mono", PCT2(0.32, 0.35));
    os->drawText("Stereo", PCT2(0.55, 0.35));
    os->drawText("8 Bit", PCT2(0.32, 0.45));
    os->drawText("16 Bit", PCT2(0.55, 0.45));

    if(button("Confirm", PCT4(0.35, 0.65, 0.1, 0.1))){
        os->stopAudioStream();
        os->uninitializeAudioStream();
        os->initializeAudioStream(comp->channels, comp->samplesPerSecond, comp->bytesPerSample, 1);
        if(comp->channels == 1){
            os->setAudioStreamUpdateFunction1(&getNoiseValue);
        }else{
            os->setAudioStreamUpdateFunction2(&getNoiseValue2);
        }
        os->startAudioStream();
        sp->state = sp->previousState;
    }
    if(button("Cancel", PCT4(0.55, 0.65, 0.1, 0.1))){
        sp->state = sp->previousState;
    }
}

static void runStartState(){
    SynthComposition* comp = &sp->currentComposition;
    os->setColor2D(0.5, 0.6, 0.7, 1);
    os->fillRectangle(PCT4(0, 0, 1, 1));

    if(u32Input(&comp->samplesPerSecond, PCT4(0.55, 0.25, 0.08, 0.05))){
        comp->samplesPerSecond = clamp(comp->samplesPerSecond, 1, 48000);
    }   

    bool mono = comp->channels == 1;
    bool stereo = comp->channels == 2;
    bool b8 = comp->bytesPerSample == 1;
    bool b16 = comp->bytesPerSample == 2;
    if(checkBox(&mono, PCT4(0.4, 0.35, 0.03, 0.05))){
        comp->channels = 1;
    }
    if(checkBox(&stereo, PCT4(0.645, 0.35, 0.03, 0.05))){
        comp->channels = 2;
    }
    if(checkBox(&b8, PCT4(0.4, 0.45, 0.03, 0.05))){
        comp->bytesPerSample = 1;
    }
    if(checkBox(&b16, PCT4(0.645, 0.45, 0.03, 0.05))){
        comp->bytesPerSample = 2;
    }

    os->setColor2D(0, 0, 0, 1);
    os->setFontSize(PCT1V(0.05));
    os->drawText("Sample Rate", PCT2(0.37, 0.25));
    os->drawText("Mono", PCT2(0.32, 0.35));
    os->drawText("Stereo", PCT2(0.55, 0.35));
    os->drawText("8 Bit", PCT2(0.32, 0.45));
    os->drawText("16 Bit", PCT2(0.55, 0.45));

    if(button("Create New Composition", PCT4(0.375, 0.1, 0.25, 0.1))){
        os->initializeAudioStream(comp->channels, comp->samplesPerSecond, comp->bytesPerSample, 1);

        if(comp->channels == 1){
            os->setAudioStreamUpdateFunction1(&getNoiseValue);
        }else{
            os->setAudioStreamUpdateFunction2(&getNoiseValue2);
        }

        os->startAudioStream();

        sp->previousState = sp->state;
        sp->state = CREATE_COMPOSITION_STATE;
    }
    if(button("Load Composition", PCT4(0.375, 0.72, 0.25, 0.1))){
        os->buildVariableString(sp->newCompositionFile, "%s%s", os->pathToApplication, "compositions/*");
        os->getListOfFilesInDirectory(sp->newCompositionFile, sp->listBuffer, &sp->listLength);
        sp->previousState = sp->state;
        sp->state = LOAD_COMPOSITION_STATE;
        sp->loadScreenScrollY = 0;
    }

}

static void initializeApplication(Synthposer* synthposer){
    sp = synthposer;
    os = sp->os;

    sp->prng = PRNG(os->getSystemTime());

    sp->masterVolume = 0.5;
    sp->baseFrequency = 110;
    sp->frequencyMultiple = pow(2.0, 1.0 / 12.0);
    
    sp->gui.activeInput = -1;

    sp->debugPrintStartYPos = 10;
    sp->debugPrintXPosition = 10;
    sp->debugPrintYPosition = sp->debugPrintStartYPos;
    sp->debugPrintYMoveAmt = 12;

    initStandardSynthKeyboard(&sp->standardKeyboard);
    sp->currentKeyboard = &sp->standardKeyboard;
    sp->keyboardOctave = 2;

    sp->seqMeasureSpace = 0.1;
    sp->seqKeySpace = sp->seqMeasureSpace * 0.125;
    sp->measureSpace = 0.1;
    sp->currentComposition.tempo = 330;
    sp->currentComposition.loopEnd = 1;
    sp->currentComposition.previousTempo = sp->currentComposition.tempo;
    sp->currentComposition.beatsPerMeasure = 4;
    sp->currentComposition.divisionsPerBeat = 4;
    sp->currentComposition.bytesPerSample = 2;
    sp->currentComposition.samplesPerSecond = 44100;
    sp->currentComposition.channels = 2;
    addMeasures(8, 4, 4);
    sp->songInitialLength = sp->currentComposition.lengthInSeconds;

    sp->deleteMode = DELETE_MODE_CLICK;
    sp->displayTempo = sp->currentComposition.tempo;
    sp->measuresToAdd = 1;
    sp->beatWidth = os->windowResolution.x * 0.025;

    os->createSprite2D(&sp->keyboardSprite, KEYBOARD_WIDTH, KEYBOARD_HEIGHT, os->BITMAP_FORMAT_RGBA8_UNSIGNED, (void*)KEYBOARD_PIXELS);
}

extern "C" void updateApplication(Synthposer* synthposer){
    sp = synthposer;
    os = sp->os;

    sp->debugPrintYPosition = sp->debugPrintStartYPos;

    os->begin2DRender();

    os->clearRenderTarget2D(0.7, 0.8, 0.9, 1);
    os->renderSprite2D(&sp->keyboardSprite, 0, 0, os->windowResolution.x, os->windowResolution.y);

    os->clearRenderTarget2D(0.7, 0.8, 0.9, 1);
    initializeGUI(&sp->gui);

    switch(sp->state){
        case START_STATE:{
            runStartState();
            break;
        }
        case CREATE_COMPOSITION_STATE:{
            runCreateCompositionState();
            break;
        }
        case CREATE_INSTRUMENT_STATE:{
            runCreateInstrumentState();
            break;
        }
        case LOAD_INSTRUMENT_STATE:{
            runLoadInstrumentState();
            break;
        }
        case LOAD_PERCUSSION_SAMPLE_STATE:{
            runLoadPercussionSampleState();
            break;
        }
        case LOAD_COMPOSITION_STATE:{;
            runLoadCompositionState();
            break;
        }
        case EDIT_TRACK_STATE:{
            runEditTrackState();
            break;
        }
        case EDIT_PERCUSSION_SET_STATE:{
            runEditPercussionSetState();
            break;
        }
        case EDIT_AUDIO_SETTINGS_STATE:{
            runEditAudioSettingsState();
            break;
        }
    }

    sp->previousLeftMouse = os->mouseButtons[os->MOUSE_BUTTON_LEFT];
    sp->previousRightMouse = os->mouseButtons[os->MOUSE_BUTTON_RIGHT];

#ifdef DEBUG_BUILD
    debugPrint("delta time: %f", os->deltaTime);
#endif

    finalizeGUI();
    os->end2DRender();
}