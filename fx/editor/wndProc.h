LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if (GameUI::ui.HandleMessage(hWnd, message, wParam, lParam)) return 0;
	switch (message)
	{
	/*case WM_CREATE:
	{
		RAWINPUTDEVICE rid;
		rid.usUsagePage = 0x01;       // Generic Desktop Controls
		rid.usUsage = 0x02;           // Mouse
		rid.dwFlags = RIDEV_INPUTSINK; // ѕолучать ввод даже в фоне
		rid.hwndTarget = hWnd;

		if (!RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
			// ќшибка регистрации (можно логировать)
		}
		break;
	}

	case WM_INPUT: {
		UINT dwSize = sizeof(RAWINPUT);
		static BYTE lpb[sizeof(RAWINPUT)];

		GetRawInputData((HRAWINPUT)lParam, RID_INPUT, lpb, &dwSize, sizeof(RAWINPUTHEADER));
		RAWINPUT* raw = (RAWINPUT*)lpb;

		if (raw->header.dwType == RIM_TYPEMOUSE) {
			// ѕровер€ем, было ли это колесико
			if (raw->data.mouse.usButtonFlags & RI_MOUSE_WHEEL) {
				short wheelDelta = (short)raw->data.mouse.usButtonData;
				// ¬от теперь у вас есть значение прокрутки!
				editor::VsTextCurorPos.mouseDelta = wheelDelta;
			}
		}
		break;
	}*/


	case WM_SIZE:
	{
		width = LOWORD(lParam);
		height = HIWORD(lParam);
		resize = true;
		return 0;
	}

	case WM_MOUSEMOVE:
		
		break;

	case WM_SETCURSOR:

		/*switch (editor::ui::cursorID)
		{
		case 0:
			SetCursor(LoadCursor(NULL, IDC_ARROW));
			break;
		case 1:
			SetCursor(LoadCursor(NULL, IDC_SIZEWE));
			break;
		case 2:
			SetCursor(LoadCursor(NULL, IDC_SIZEWE));
			break;
		case 3:
			SetCursor(LoadCursor(NULL, IDC_SIZENS));
			break;
		case 4:
			SetCursor(LoadCursor(NULL, IDC_CROSS));
			break;
		case 5:
			SetCursor(LoadCursor(NULL, IDC_IBEAM));
			break;
		}
		*/
		// ѕровер€ем, что мышь находитс€ над клиентской (игровой) зоной окна
		if (LOWORD(lParam) == HTCLIENT)
		{
			// ”станавливаем NULL (скрыт) или IDC_ARROW (стрелка)
			SetCursor(gameCam && !gameUiCapturesInput ? NULL : LoadCursor(NULL, IDC_ARROW));
			return TRUE; // —ообщаем Windows, что обработали курсор сами
		}
		break;
		


	case WM_MOUSEWHEEL:
	{
		auto delta = GET_WHEEL_DELTA_WPARAM(wParam);

		if (uiContext == uiContext_::camera)
		{
			editor::ViewCam::Wheel(delta);
		}

		if (uiContext == uiContext_::timeline)
		{
			editor::TimeLine::Wheel(delta);
		}

		break;
	}

	case WM_KEYUP:
	{
		if (wParam == VK_SPACE && inputController.jumpKeyIsDown)
		{
			inputController.jumpKeyIsDown = false;
			// A new press may arrive before physics consumes this pair.
			if (!inputController.jumpReleased)
			{
				inputController.releasedJumpDownTime = inputController.jumpKeyDownTime;
				inputController.jumpKeyUpTime = (DWORD)GetMessageTime();
				inputController.jumpReleased = true;
			}
		}
		break;
	}
	case WM_SYSKEYUP:
	{
		break;
	}


	case WM_CHAR:
		break;
	case WM_KEYDOWN:
	{
		if (wParam == VK_SPACE && !(lParam & (1 << 30)))
		{
			inputController.jumpKeyIsDown = true;
			inputController.jumpKeyDownTime = (DWORD)GetMessageTime();
		}

		switch (wParam)
		{
			case VK_SPACE:
				//editor::TimeLine::Space();
				break;
			case VK_ESCAPE:
				//editor::ViewCam::ToggleViewMode();
				gameCam = !gameCam;
				// —инхронизируем viewCam.overRide с gameCam:
				// когда gameCam == true (игра), overRide должен быть false (используем камеру персонажа)
				// когда gameCam == false (редактор), overRide должен быть true (используем редакторскую камеру)
				#if EditMode
				Camera::viewCam.overRide = !gameCam;
				#endif
				//SetCursor(Loop::gameCam ? NULL : LoadCursor(NULL, IDC_ARROW));
				break;
			case 'A':
				//editor::ViewCam::AxisCamYaw(-90);
				break;
			case 'D':
				//editor::ViewCam::AxisCamYaw(90);
				break;
			case 'S':
				//editor::ViewCam::AxisCamPitch(0);
				break;
			case 'X':
				//editor::ViewCam::AxisCamPitch(90);
				break;
			case 'W':
				//editor::ViewCam::AxisCamPitch(-90);
				break;
			case VK_LEFT:
				//editor::paramEdit::cursorPos--;
				break;
			case VK_RIGHT:
				//editor::paramEdit::cursorPos++;
				break;
			case VK_HOME:
				editor::paramEdit::cursorPos = 0;;
				break;
			case VK_END:
				editor::paramEdit::cursorPos = INT_MAX;
				break;
		}

		
	}
	case WM_LBUTTONUP:
	{
		editor::paramEdit::action = false;
		break;
	}
	case WM_MBUTTONUP:
	{
		editor::paramEdit::action = false;
		break;
	}
	case WM_RBUTTONUP:
	{
		editor::paramEdit::action = false;
		break;
	}

	case WM_LBUTTONDBLCLK:
		editor::ui::dblClk = true;

	case WM_LBUTTONDOWN:
	{
		editor::ui::mouseLastPos = editor::ui::GetCusorPos();
		editor::ViewCam::lbDown();
		break;
	}

	case WM_MBUTTONDOWN:
	{
		editor::ui::mouseLastPos = editor::ui::GetCusorPos();
		editor::ViewCam::mbDown();
		break;
	}

	case WM_RBUTTONDOWN:
	{
		editor::ui::mouseLastPos = editor::ui::GetCusorPos();
		editor::ViewCam::rbDown();
		editor::paramEdit::rbDown();
		break;
	}

	case WM_SYSKEYDOWN:
	{
		if (editor::isKeyDown(CAM_KEY))
		{
			if (editor::isKeyDown(VK_LEFT)) {
				editor::TimeLine::Left();
			}
			if (editor::isKeyDown(VK_RIGHT)) {
				editor::TimeLine::Right();
			}
		}
		break;
	}

	case WM_CLOSE:
		PostQuitMessage(0);
		break;

	default:
	//	editor::ui::dblClk = false;
		return DefWindowProc(hWnd, message, wParam, lParam);
	}

	return 0;
}