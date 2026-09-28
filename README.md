# Real time tide forecast display
This is a real time tide forecast display that runs on a Waveshare E-Paper display. The display shows the current tide level and if it is rising or dropping, and the amount of time until the tide drops below, or rises above 3ft (the depth at which you can no longer take a small boat onto Cuesta Inlet/Morro Bay). On the right side of the screen it displays a graph with the forecasted tides and a dotted line to show the danger zone below 3 ft.

The data for these predictions is based on the NOAA data from Port San Luis in Avila Beach.

![image](C:/Users/samed/OneDrive/Documents/Arduino/tide_display/docs/exampleoutput.jpg)

## Water takes time to travel
At the back ends of Morro bay, close to Cuesta Inlet, water takes time to flow back and forth. It takes roughly 45 minutes for the water flowing through the mouth of Morro Bay to reach Cuesta inlet. This means that the tides will be roughly 45 minutes behind what the tide forecast predicts. Practically, this should not affect your decisions for when to go boating on Morro Bay; you will always have an extra 45 minutes to make it back when the tide is going out, and if the tide is coming in your will not be able to put your boat in the water until the water does come in.

Happy Boating!