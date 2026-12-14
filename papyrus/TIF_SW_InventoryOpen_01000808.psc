Scriptname TIF_SW_InventoryOpen_01000808 Extends TopicInfo Hidden

Function Fragment_0(ObjectReference akSpeakerRef)
    if akSpeakerRef != None
        akSpeakerRef.SendModEvent("ShadowWolf_InventoryRequest", "", 0.0)
    endif
EndFunction
